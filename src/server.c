#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <time.h>

#include "accounts.h"
#include "questions.h"

#define MAX_CLIENTS 100
#define BUFFER_SIZE 1024
#ifndef SELECTION_SECONDS
#define SELECTION_SECONDS 30
#endif
#define SECONDARY_SECONDS 30
#define MAIN_SECONDS 60
#define INITIAL_SCORE_CENTS 1000
#define INITIAL_SKIPS 2
#define OUTPUT_SIZE (4 * BUFFER_SIZE)
#define NS_PER_SECOND INT64_C(1000000000)
#define LOG_FILE "data/server.log"

typedef struct
{
    int fd;
    unsigned long long connection_id;
    unsigned int account_id;
    char username[USERNAME_MAX + 1];
    char input[BUFFER_SIZE];
    size_t input_len;
    char output[OUTPUT_SIZE];
    size_t output_len;
    int output_full;
    char answer;
    unsigned int answer_order;
    int eliminated;
    int score_cents;
    int skips_left;
} Client;

typedef enum
{
    WAITING,
    SELECTING,
    PLAYING
} GamePhase;

typedef struct
{
    Client *players[MAX_CLIENTS];
    int player_count;
    GamePhase phase;
    unsigned int game_id;
    unsigned int round_id;
    int64_t deadline;
    unsigned int answer_order;
    int departed_secondary_points;
    int main_round_points;
    QuestionBank questions;
    const Question *question;
    Client *main_player;
} Lobby;

static Lobby lobby;
static FILE *log_file;
static int log_failed;
static unsigned long long last_connection_id;

static int open_log(void)
{
    if (log_file != NULL)
        return 1;
    log_file = fopen(LOG_FILE, "a");
    if (log_file == NULL)
    {
        perror(LOG_FILE);
        return 0;
    }
    log_failed = 0;
    return 1;
}

static int write_log(const char *level, const char *format, ...)
{
    if (log_file == NULL || log_failed)
        return 0;

    int saved_errno = errno;
    time_t now = time(NULL);
    struct tm local;
    char timestamp[32];
    if (now == (time_t)-1 || localtime_r(&now, &local) == NULL ||
        strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%S%z", &local) == 0)
    {
        fputs("Không lấy được thời gian ghi log.\n", stderr);
        log_failed = 1;
        errno = saved_errno;
        return 0;
    }

    int ok = fprintf(log_file, "%s %s ", timestamp, level) >= 0;
    va_list args;
    va_start(args, format);
    if (vfprintf(log_file, format, args) < 0)
        ok = 0;
    va_end(args);
    if (fputc('\n', log_file) == EOF || fflush(log_file) != 0)
        ok = 0;
    if (!ok)
    {
        fprintf(stderr, "Không ghi được %s: %s\n", LOG_FILE, strerror(errno));
        log_failed = 1;
    }
    errno = saved_errno;
    return ok;
}

static void close_log(void)
{
    if (log_file == NULL)
        return;
    if (fclose(log_file) != 0)
        perror(LOG_FILE);
    log_file = NULL;
}

static int find_player(const Client *client)
{
    for (int i = 0; i < lobby.player_count; i++)
    {
        if (lobby.players[i] == client)
            return i;
    }
    return -1;
}

static void queue_output(Client *client, const char *format, ...)
{
    if (client->output_full)
        return;

    char *tail = client->output + client->output_len;
    size_t space_left = sizeof(client->output) - client->output_len;
    va_list args;
    va_start(args, format);
    int length = vsnprintf(tail, space_left, format, args);
    va_end(args);

    if (length < 0 || (size_t)length >= space_left)
    {
        *tail = '\0';
        client->output_full = 1;
        write_log("ERROR", "event=OUTPUT_FULL connection=%llu account=%u",
                  client->connection_id, client->account_id);
        return;
    }
    client->output_len += (size_t)length;
}

static void queue_lobby(Client *client)
{
    queue_output(client, "LOBBY %d %s\n", lobby.player_count,
                 lobby.players[0] == client ? "HOST" : "PLAYER");
}

static void notify_lobby(void)
{
    for (int i = 0; i < lobby.player_count; i++)
    {
        queue_lobby(lobby.players[i]);
    }
}

static int64_t monotonic_time(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        write_log("ERROR", "event=CLOCK_ERROR errno=%d", errno);
        perror("clock_gettime");
        close_log();
        exit(EXIT_FAILURE);
    }
    return (int64_t)now.tv_sec * NS_PER_SECOND + now.tv_nsec;
}

static int64_t secondary_deadline(void)
{
    return lobby.deadline - (MAIN_SECONDS - SECONDARY_SECONDS) * NS_PER_SECOND;
}

static void open_question(void)
{
    lobby.round_id++;
    lobby.answer_order = 0;
    lobby.question = next_question(&lobby.questions);
    for (int i = 0; i < lobby.player_count; i++)
    {
        lobby.players[i]->answer = '\0';
    }
}

static void start_selection(int64_t now)
{
    lobby.phase = SELECTING;
    lobby.deadline = now + SELECTION_SECONDS * NS_PER_SECOND;
    lobby.main_player = NULL;
    open_question();
    write_log("INFO", "event=SELECTION_STARTED game=%u round=%u question=%u retry=%d",
              lobby.game_id, lobby.round_id, lobby.question->id, lobby.round_id > 1);
    const char *retry = lobby.round_id > 1 ? "SELECTION_RETRY\n" : "";
    for (int i = 0; i < lobby.player_count; i++)
    {
        queue_output(lobby.players[i], "%sQUESTION\t%u\t%u\t%u\t%d\t%s\n", retry,
                     lobby.game_id, lobby.round_id, lobby.question->id, SELECTION_SECONDS,
                     lobby.question->fields);
    }
}

static void start_official_round(Client *main_player, int64_t now)
{
    lobby.phase = PLAYING;
    lobby.main_player = main_player;
    lobby.deadline = now + MAIN_SECONDS * NS_PER_SECOND;
    lobby.departed_secondary_points = 0;
    lobby.main_round_points = main_player->score_cents;
    open_question();
    write_log("INFO", "event=ROUND_STARTED game=%u round=%u question=%u main_account=%u main_connection=%llu",
              lobby.game_id, lobby.round_id, lobby.question->id, main_player->account_id,
              main_player->connection_id);
    for (int i = 0; i < lobby.player_count; i++)
    {
        Client *player = lobby.players[i];
        if (player->eliminated)
            continue;

        int is_main = player == main_player;
        queue_output(player, "ROLE %s %s\nPLAYER_STATE %d %d\nROUND_QUESTION\t%u\t%u\t%u\t%d\t%s\n",
                     is_main ? "MAIN" : "SECONDARY", main_player->username,
                     player->score_cents, player->skips_left, lobby.game_id, lobby.round_id,
                     lobby.question->id, is_main ? MAIN_SECONDS : SECONDARY_SECONDS, lobby.question->fields);
    }
}

static int all_players_answered(void)
{
    for (int i = 0; i < lobby.player_count; i++)
    {
        if (!lobby.players[i]->eliminated && lobby.players[i]->answer == '\0')
            return 0;
    }
    return 1;
}

static void queue_round_result(Client *client, char correct_answer, const char *status, int gain)
{
    write_log("INFO", "event=ROUND_RESULT game=%u round=%u connection=%llu account=%u status=%s correct=%c before=%d change=%d after=%d",
              lobby.game_id, lobby.round_id, client->connection_id, client->account_id,
              status, correct_answer, client->score_cents - gain, gain, client->score_cents);
    queue_output(client, "ROUND_RESULT %c %s %d %d\n", correct_answer, status, client->score_cents, gain);
}

static int eliminate_player(Client *player, char correct_answer)
{
    int lost_points = player->score_cents;
    player->score_cents = 0;
    player->eliminated = 1;
    queue_round_result(player, correct_answer, player->answer == '\0' ? "TIMEOUT" : "WRONG", -lost_points);
    return lost_points;
}

static void return_to_lobby(void)
{
    lobby.phase = WAITING;
    lobby.question = NULL;
    lobby.main_player = NULL;
    clear_questions(&lobby.questions);
    notify_lobby();
}

static void finish_game(const Client *winner)
{
    write_log("INFO", "event=GAME_FINISHED game=%u round=%u outcome=%s winner_account=%u score=%d",
              lobby.game_id, lobby.round_id, winner != NULL ? "WIN" : "NO_WINNER",
              winner != NULL ? winner->account_id : 0, winner != NULL ? winner->score_cents : 0);
    for (int i = 0; i < lobby.player_count; i++)
    {
        Client *player = lobby.players[i];
        if (winner != NULL)
            queue_output(player, "GAME_WON %s %d\n", winner->username, winner->score_cents);
        else
            queue_output(player, "GAME_NO_WINNER\n");
    }
    return_to_lobby();
}

typedef struct
{
    Client *correct_players[MAX_CLIENTS];
    int correct_count;
    int wrong_points;
} SecondaryResults;

static int compare_answer_order(const void *left, const void *right)
{
    const Client *first = *(Client *const *)left;
    const Client *second = *(Client *const *)right;
    return (first->answer_order > second->answer_order) - (first->answer_order < second->answer_order);
}

static SecondaryResults classify_secondary_players(char correct_answer)
{
    SecondaryResults result = {.wrong_points = lobby.departed_secondary_points};
    for (int i = 0; i < lobby.player_count; i++)
    {
        Client *player = lobby.players[i];
        if (player == lobby.main_player)
            continue;
        if (player->eliminated)
            queue_round_result(player, correct_answer, "SPECTATOR", 0);
        else if (player->answer == correct_answer)
            result.correct_players[result.correct_count++] = player;
        else
            result.wrong_points += eliminate_player(player, correct_answer);
    }
    return result;
}

static void award_secondary_points(SecondaryResults *result, char correct_answer, int pool)
{
    if (result->correct_count == 0)
        return;

    qsort(result->correct_players, (size_t)result->correct_count,
          sizeof(result->correct_players[0]), compare_answer_order);
    int share = pool / result->correct_count;
    int remainder = pool % result->correct_count;
    for (int i = 0; i < result->correct_count; i++)
    {
        Client *player = result->correct_players[i];
        int gain = share + (i < remainder);
        player->score_cents += gain;
        queue_round_result(player, correct_answer, "CORRECT", gain);
    }

}

static void resolve_correct_main(int64_t now)
{
    char correct_answer = lobby.question->answer;
    SecondaryResults result = classify_secondary_players(correct_answer);

    lobby.main_player->score_cents += result.wrong_points;
    queue_round_result(lobby.main_player, correct_answer, "MAIN", result.wrong_points);
    award_secondary_points(&result, correct_answer, 0);
    if (result.correct_count > 0)
        start_official_round(lobby.main_player, now);
    else
        finish_game(lobby.main_player);
}

static void resolve_failed_main(int64_t now)
{
    char correct_answer = lobby.question->answer;
    SecondaryResults result = classify_secondary_players(correct_answer);
    if (lobby.main_player != NULL)
        eliminate_player(lobby.main_player, correct_answer);

    award_secondary_points(&result, correct_answer, lobby.main_round_points);
    if (result.correct_count == 0)
        finish_game(NULL);
    else if (result.correct_count == 1)
        finish_game(result.correct_players[0]);
    else
        start_official_round(result.correct_players[0], now);
}

static void resolve_skipped_round(int64_t now)
{
    char correct_answer = lobby.question->answer;
    SecondaryResults result = classify_secondary_players(correct_answer);
    if (result.correct_count == 0)
    {
        queue_round_result(lobby.main_player, correct_answer, "SKIPPED", 0);
        finish_game(lobby.main_player);
        return;
    }

    int retained = lobby.main_round_points / 2;
    int transferred = lobby.main_round_points - retained;
    lobby.main_player->score_cents = retained;
    queue_round_result(lobby.main_player, correct_answer, "SKIPPED", -transferred);
    award_secondary_points(&result, correct_answer, transferred + result.wrong_points);
    start_official_round(lobby.main_player, now);
}

static void finish_round_if_ready(int64_t now)
{
    if (lobby.phase != PLAYING)
        return;
    int skipped = lobby.main_player != NULL && lobby.main_player->answer == 'S';
    if (now < secondary_deadline() && !all_players_answered())
        return;
    if (lobby.main_player != NULL && lobby.main_player->answer == '\0' && now < lobby.deadline)
        return;

    if (skipped)
        resolve_skipped_round(now);
    else if (lobby.main_player != NULL && lobby.main_player->answer == lobby.question->answer)
        resolve_correct_main(now);
    else
        resolve_failed_main(now);
}

static void retry_selection_if_needed(int64_t now)
{
    if (lobby.phase != SELECTING)
        return;

    if (now < lobby.deadline && !all_players_answered())
        return;

    start_selection(now);
}

static void leave_lobby(Client *client, const char *reason)
{
    int index = find_player(client);
    if (index == -1)
        return;

    if (lobby.phase == PLAYING && client != lobby.main_player && !client->eliminated)
        lobby.departed_secondary_points += client->score_cents;

    // Giữ thứ tự vào phòng. Người đầu tiên còn lại là chủ phòng.
    lobby.player_count--;
    for (int i = index; i < lobby.player_count; i++)
    {
        lobby.players[i] = lobby.players[i + 1];
    }
    lobby.players[lobby.player_count] = NULL;
    write_log("INFO", "event=LOBBY_LEFT game=%u round=%u connection=%llu account=%u reason=%s phase=%d score=%d eliminated=%d main=%d remaining=%d",
              lobby.game_id, lobby.round_id, client->connection_id, client->account_id,
              reason, lobby.phase, client->score_cents, client->eliminated,
              client == lobby.main_player, lobby.player_count);
    if (index == 0 && lobby.player_count > 0)
        write_log("INFO", "event=HOST_CHANGED account=%u connection=%llu",
                  lobby.players[0]->account_id, lobby.players[0]->connection_id);

    if (lobby.player_count == 0)
    {
        if (lobby.phase != WAITING)
            write_log("INFO", "event=GAME_FINISHED game=%u round=%u outcome=ABANDONED",
                      lobby.game_id, lobby.round_id);
        lobby.phase = WAITING;
        lobby.question = NULL;
        lobby.main_player = NULL;
        clear_questions(&lobby.questions);
    }
    else if (lobby.phase == WAITING)
        notify_lobby();
    else if (lobby.phase == PLAYING)
    {
        if (client == lobby.main_player)
            lobby.main_player = NULL;
        finish_round_if_ready(monotonic_time());
    }
    else if (lobby.phase == SELECTING && lobby.player_count == 1)
    {
        write_log("INFO", "event=GAME_FINISHED game=%u round=%u outcome=WIN reason=LAST_PLAYER_SELECTION winner_account=%u score=%d",
                  lobby.game_id, lobby.round_id, lobby.players[0]->account_id,
                  lobby.players[0]->score_cents);
        queue_output(lobby.players[0], "GAME_WON\n");
        return_to_lobby();
    }
    else if (lobby.phase == SELECTING)
        retry_selection_if_needed(monotonic_time());
}

static const char *handle_lobby_command(Client *client, const char *command)
{
    if (client->account_id == 0)
        return "401 NOT_LOGGED_IN\n";
    if (lobby.phase != WAITING)
        return "409 GAME_IN_PROGRESS\n";

    int index = find_player(client);
    if (strcmp(command, "JOIN_GAME") == 0)
    {
        if (index >= 0)
        {
            queue_output(client, "200 OK\n");
            queue_lobby(client);
            return NULL;
        }
        if (lobby.player_count == MAX_CLIENTS)
            return "409 LOBBY_FULL\n";
        lobby.players[lobby.player_count++] = client;
        write_log("INFO", "event=LOBBY_JOINED connection=%llu account=%u players=%d role=%s",
                  client->connection_id, client->account_id, lobby.player_count,
                  lobby.player_count == 1 ? "HOST" : "PLAYER");
        queue_output(client, "200 OK\n");
        notify_lobby();
        return NULL;
    }

    if (index == -1)
        return "409 NOT_IN_LOBBY\n";
    if (strcmp(command, "LEAVE_GAME") == 0)
    {
        queue_output(client, "200 OK\n");
        leave_lobby(client, "LEAVE");
        return NULL;
    }

    if (index != 0)
        return "403 HOST_ONLY\n";
    if (lobby.player_count < 2)
        return "409 NOT_ENOUGH_PLAYERS\n";
    if (!load_questions(&lobby.questions))
        return "500 QUESTION_BANK_UNAVAILABLE\n";

    lobby.game_id++;
    lobby.round_id = 0;
    write_log("INFO", "event=GAME_STARTED game=%u host_account=%u players=%d",
              lobby.game_id, client->account_id, lobby.player_count);
    queue_output(client, "200 OK\n");
    for (int i = 0; i < lobby.player_count; i++)
    {
        Client *player = lobby.players[i];
        player->score_cents = INITIAL_SCORE_CENTS;
        player->skips_left = INITIAL_SKIPS;
        player->eliminated = 0;
        queue_output(player, "GAME_STARTED\n");
    }
    start_selection(monotonic_time());
    return NULL;
}

static const char *validate_round_action(const Client *client, const char *game, const char *round)
{
    if (client->account_id == 0)
        return "401 NOT_LOGGED_IN\n";
    if (find_player(client) == -1)
        return "409 NOT_IN_LOBBY\n";
    if (client->eliminated)
        return "409 PLAYER_ELIMINATED\n";

    unsigned int game_id = parse_positive_id(game);
    unsigned int round_id = parse_positive_id(round);
    if (game_id == 0 || round_id == 0)
        return "400 BAD_REQUEST\n";
    if (game_id != lobby.game_id || round_id != lobby.round_id)
        return "409 STALE_ROUND\n";
    if (lobby.phase != SELECTING && lobby.phase != PLAYING)
        return "409 ROUND_CLOSED\n";

    return NULL;
}

static const char *handle_answer(Client *client, const char *game, const char *round, const char *answer)
{
    const char *error = validate_round_action(client, game, round);
    if (error != NULL)
        return error;
    if (strlen(answer) != 1 || strchr("ABCD", answer[0]) == NULL)
        return "400 BAD_REQUEST\n";

    int64_t now = monotonic_time();
    int64_t answer_deadline = lobby.deadline;
    if (lobby.phase == PLAYING && client != lobby.main_player)
        answer_deadline = secondary_deadline();
    if (now >= answer_deadline)
        return "409 ROUND_CLOSED\n";
    if (client->answer != '\0')
        return "409 ALREADY_ANSWERED\n";

    client->answer = answer[0];
    // Vòng lặp xử lý tuần tự nên thứ tự này phân định cả các đáp án cùng thời điểm.
    client->answer_order = ++lobby.answer_order;
    write_log("INFO", "event=ANSWER game=%u round=%u connection=%llu account=%u role=%s answer=%c order=%u",
              lobby.game_id, lobby.round_id, client->connection_id, client->account_id,
              lobby.phase == SELECTING ? "SELECTING" : client == lobby.main_player ? "MAIN" : "SECONDARY",
              client->answer, client->answer_order);
    queue_output(client, "200 OK\n");
    if (lobby.phase == PLAYING)
        finish_round_if_ready(now);
    else if (client->answer == lobby.question->answer)
        start_official_round(client, now);
    else
        retry_selection_if_needed(now);
    return NULL;
}

static const char *handle_skip(Client *client, const char *game, const char *round)
{
    const char *error = validate_round_action(client, game, round);
    if (error != NULL)
        return error;
    if (lobby.phase != PLAYING || client != lobby.main_player)
        return "403 MAIN_ONLY\n";

    int64_t now = monotonic_time();
    if (now >= lobby.deadline)
        return "409 ROUND_CLOSED\n";
    if (client->answer != '\0')
        return "409 ALREADY_ANSWERED\n";
    if (client->skips_left == 0)
        return "409 NO_SKIPS_LEFT\n";

    client->skips_left--;
    client->answer = 'S'; // Đánh dấu bỏ qua cho câu hiện tại.
    write_log("INFO", "event=SKIP game=%u round=%u connection=%llu account=%u skips_left=%d",
              lobby.game_id, lobby.round_id, client->connection_id, client->account_id, client->skips_left);
    queue_output(client, "200 OK\n");
    finish_round_if_ready(now);
    return NULL;
}

// Trả NULL nếu phản hồi đã được xếp vào bộ đệm.
static const char *handle_command(Client *client, const Client *clients, char *line)
{
    char *saveptr;
    char *command = strtok_r(line, " \t\r", &saveptr);
    if (command == NULL)
        return "400 BAD_REQUEST\n";

    char *argument = strtok_r(NULL, " \t\r", &saveptr);
    if (strcmp(command, "ANSWER") == 0)
    {
        char *round = strtok_r(NULL, " \t\r", &saveptr);
        char *answer = strtok_r(NULL, " \t\r", &saveptr);
        if (argument == NULL || round == NULL || answer == NULL ||
            strtok_r(NULL, " \t\r", &saveptr) != NULL)
            return "400 BAD_REQUEST\n";
        return handle_answer(client, argument, round, answer);
    }
    if (strcmp(command, "SKIP") == 0)
    {
        char *round = strtok_r(NULL, " \t\r", &saveptr);
        if (argument == NULL || round == NULL || strtok_r(NULL, " \t\r", &saveptr) != NULL)
            return "400 BAD_REQUEST\n";
        return handle_skip(client, argument, round);
    }
    const char *username = argument;
    if (strcmp(command, "LOGOUT") == 0 && username == NULL)
    {
        if (client->account_id == 0)
            return "401 NOT_LOGGED_IN\n";
        queue_output(client, "200 OK\n");
        leave_lobby(client, "LOGOUT");
        client->account_id = 0;
        client->username[0] = '\0';
        return NULL;
    }

    if (username == NULL &&
        (strcmp(command, "JOIN_GAME") == 0 || strcmp(command, "LEAVE_GAME") == 0 ||
         strcmp(command, "START_GAME") == 0))
        return handle_lobby_command(client, command);

    char *password = strtok_r(NULL, " \t\r", &saveptr);
    if (username == NULL || password == NULL || strtok_r(NULL, " \t\r", &saveptr) != NULL)
        return "400 BAD_REQUEST\n";

    if (strcmp(command, "REGISTER") == 0)
    {
        if (client->account_id != 0)
            return "409 ALREADY_LOGGED_IN\n";
        if (!valid_username(username))
            return "400 INVALID_USERNAME\n";
        if (!valid_password(password))
            return "400 INVALID_PASSWORD\n";

        int saved = account_register(username, password);
        if (saved < 0)
            return "500 SERVER_ERROR\n";
        return saved == 1 ? "200 OK\n" : "409 USERNAME_TAKEN\n";
    }

    if (strcmp(command, "LOGIN") == 0)
    {
        if (client->account_id != 0)
            return "409 ALREADY_LOGGED_IN\n";

        unsigned int account_id;
        int valid = account_login(username, password, &account_id);
        if (valid < 0)
            return "500 SERVER_ERROR\n";
        if (valid == 0)
            return "401 INVALID_CREDENTIALS\n";

        for (size_t i = 0; i < MAX_CLIENTS; i++)
        {
            if (clients[i].account_id == account_id)
                return "409 ALREADY_LOGGED_IN\n";
        }
        client->account_id = account_id;
        snprintf(client->username, sizeof(client->username), "%s", username);
        return "200 OK\n";
    }

    return "400 BAD_REQUEST\n";
}

static void dispatch_command(Client *client, const Client *clients, char *line)
{
    char *command = line + strspn(line, " \t\r");
    unsigned int previous_account = client->account_id;
    unsigned int game_id = lobby.game_id;
    unsigned int round_id = lobby.round_id;
    const char *reply = handle_command(client, clients, line);
    const char *actions[] = {"REGISTER", "LOGIN", "LOGOUT", "JOIN_GAME",
                             "LEAVE_GAME", "START_GAME", "ANSWER", "SKIP"};
    const char *action = "UNKNOWN";
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++)
    {
        if (strcmp(command, actions[i]) == 0)
        {
            action = actions[i];
            break;
        }
    }
    int authentication = strcmp(action, "REGISTER") == 0 ||
                         strcmp(action, "LOGIN") == 0 || strcmp(action, "LOGOUT") == 0;
    if (authentication || (reply != NULL && reply[0] != '2'))
    {
        const char *result = reply != NULL ? reply : "200 OK\n";
        const char *reason = result + 4;
        write_log(result[0] == '2' ? "INFO" : "WARN",
                  "event=COMMAND action=%s connection=%llu account=%u game=%u round=%u status=%.3s reason=%.*s",
                  action, client->connection_id,
                  previous_account != 0 ? previous_account : client->account_id,
                  game_id, round_id, result, (int)strcspn(reason, "\r\n"), reason);
    }
    if (reply != NULL)
        queue_output(client, "%s", reply);
}

static int process_next_line(Client *client, const Client *clients)
{
    char *newline = memchr(client->input, '\n', client->input_len);
    if (newline == NULL)
    {
        if (client->input_len == sizeof(client->input))
            write_log("WARN", "event=INPUT_REJECTED connection=%llu account=%u reason=LINE_TOO_LONG",
                      client->connection_id, client->account_id);
        return client->input_len < sizeof(client->input);
    }

    size_t length = (size_t)(newline - client->input);
    if (memchr(client->input, '\0', length) != NULL)
    {
        write_log("WARN", "event=INPUT_REJECTED connection=%llu account=%u reason=EMBEDDED_NUL",
                  client->connection_id, client->account_id);
        queue_output(client, "400 BAD_REQUEST\n");
    }
    else
    {
        *newline = '\0';
        dispatch_command(client, clients, client->input);
    }

    size_t consumed = length + 1;
    client->input_len -= consumed;
    memmove(client->input, client->input + consumed, client->input_len);
    sodium_memzero(client->input + client->input_len, consumed);
    return !client->output_full;
}

static int is_temporary_io_error(void)
{
    return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

// read_client() và write_client() trả 1 để giữ kết nối, 0 để đóng.
static int read_client(Client *client, const Client *clients)
{
    char *input_tail = client->input + client->input_len;
    size_t space_left = sizeof(client->input) - client->input_len;
    ssize_t bytes_received = recv(client->fd, input_tail, space_left, 0);
    if (bytes_received < 0)
    {
        int temporary = is_temporary_io_error();
        if (!temporary)
            write_log("ERROR", "event=RECV_ERROR connection=%llu account=%u errno=%d",
                      client->connection_id, client->account_id, errno);
        return temporary;
    }
    if (bytes_received == 0)
        return 0;

    client->input_len += (size_t)bytes_received;
    return process_next_line(client, clients);
}

static int write_client(Client *client, const Client *clients)
{
    ssize_t bytes_sent = send(client->fd, client->output, client->output_len, MSG_NOSIGNAL);
    if (bytes_sent < 0)
    {
        int temporary = is_temporary_io_error();
        if (!temporary)
            write_log("ERROR", "event=SEND_ERROR connection=%llu account=%u errno=%d",
                      client->connection_id, client->account_id, errno);
        return temporary;
    }
    if (bytes_sent == 0)
        return 0;

    client->output_len -= (size_t)bytes_sent;
    memmove(client->output, client->output + bytes_sent, client->output_len);
    client->output[client->output_len] = '\0';

    // Dòng tiếp theo có thể đã nằm sẵn trong bộ đệm nhận.
    return client->output_len != 0 || process_next_line(client, clients);
}

static void close_client(Client *client)
{
    printf("Client %d disconnected.\n", client->fd);
    const char *reason = client->output_full ? "OUTPUT_FULL" : "DISCONNECT";
    write_log("INFO", "event=CONNECTION_CLOSED connection=%llu fd=%d account=%u reason=%s",
              client->connection_id, client->fd, client->account_id, reason);
    leave_lobby(client, reason);
    close(client->fd);
    sodium_memzero(client, sizeof(*client));
    client->fd = -1;
}

static int set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    return flags < 0 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static void accept_client(int listener, Client *clients)
{
    int fd = accept(listener, NULL, NULL);
    if (fd == -1)
    {
        if (!is_temporary_io_error())
        {
            write_log("ERROR", "event=ACCEPT_ERROR errno=%d", errno);
            perror("accept");
        }
        return;
    }

    for (size_t i = 0; fd < FD_SETSIZE && i < MAX_CLIENTS; i++)
    {
        Client *client = &clients[i];
        if (client->fd != -1)
            continue;
        if (set_nonblocking(fd) == -1)
        {
            write_log("ERROR", "event=CONNECTION_REJECTED fd=%d reason=FCNTL_ERROR errno=%d", fd, errno);
            perror("fcntl");
            close(fd);
            return;
        }
        if (last_connection_id == ULLONG_MAX)
        {
            write_log("ERROR", "event=CONNECTION_REJECTED fd=%d reason=ID_EXHAUSTED", fd);
            close(fd);
            return;
        }
        client->fd = fd;
        client->connection_id = ++last_connection_id;
        write_log("INFO", "event=CONNECTION_OPEN connection=%llu fd=%d", client->connection_id, fd);
        printf("Client %d connected.\n", fd);
        return;
    }
    write_log("WARN", "event=CONNECTION_REJECTED fd=%d reason=%s",
              fd, fd >= FD_SETSIZE ? "FD_LIMIT" : "CAPACITY");
    close(fd);
}

int main()
{
    if (accounts_init() != 0)
    {
        fprintf(stderr, "Không khởi tạo được libsodium hoặc data/accounts.tsv.\n");
        return EXIT_FAILURE;
    }
    if (!open_log())
        return EXIT_FAILURE;

    write_log("INFO", "event=SERVER_STARTING");
    int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == -1)
    {
        write_log("ERROR", "event=STARTUP_ERROR operation=socket errno=%d", errno);
        perror("socket");
        close_log();
        return EXIT_FAILURE;
    }
    if (listener >= FD_SETSIZE)
    {
        write_log("ERROR", "event=STARTUP_ERROR operation=socket reason=FD_LIMIT");
        fprintf(stderr, "Socket máy chủ vượt giới hạn của select().\n");
        close(listener);
        close_log();
        return EXIT_FAILURE;
    }
    if (set_nonblocking(listener) == -1)
    {
        write_log("ERROR", "event=STARTUP_ERROR operation=fcntl errno=%d", errno);
        perror("fcntl");
        close(listener);
        close_log();
        return EXIT_FAILURE;
    }

    struct sockaddr_in server_addr = {0};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(8080);
    server_addr.sin_addr.s_addr = INADDR_ANY;

    int opt = 1;
    if (setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1)
    {
        write_log("ERROR", "event=STARTUP_ERROR operation=setsockopt errno=%d", errno);
        perror("setsockopt");
        close(listener);
        close_log();
        return EXIT_FAILURE;
    }
    if (bind(listener, (struct sockaddr *)&server_addr, sizeof(server_addr)) == -1 ||
        listen(listener, MAX_CLIENTS) == -1)
    {
        write_log("ERROR", "event=STARTUP_ERROR operation=bind_or_listen errno=%d", errno);
        perror("bind/listen");
        close(listener);
        close_log();
        return EXIT_FAILURE;
    }

    static Client clients[MAX_CLIENTS];
    for (size_t i = 0; i < MAX_CLIENTS; i++)
    {
        clients[i].fd = -1;
    }

    printf("Server is listening on port 8080...\n");
    write_log("INFO", "event=SERVER_LISTENING port=8080");
    while (1)
    {
        int64_t wake_at = 0;
        if (lobby.phase == SELECTING || lobby.phase == PLAYING)
        {
            int64_t now = monotonic_time();
            retry_selection_if_needed(now);
            finish_round_if_ready(now);
            if (lobby.phase == SELECTING)
                wake_at = lobby.deadline;
            else if (lobby.phase == PLAYING)
            {
                int64_t secondary_limit = secondary_deadline();
                wake_at = now < secondary_limit ? secondary_limit : lobby.deadline;
            }
        }

        int closed_client = 0;
        for (int i = 0; i < MAX_CLIENTS; i++)
        {
            if (clients[i].fd != -1 && clients[i].output_full)
            {
                close_client(&clients[i]);
                closed_client = 1;
            }
        }
        // Rời phòng có thể tạo thêm thông báo và làm thay đổi thời hạn.
        if (closed_client)
            continue;

        fd_set read_fds;
        fd_set write_fds;
        FD_ZERO(&read_fds);
        FD_ZERO(&write_fds);
        FD_SET(listener, &read_fds);
        int max_fd = listener;

        for (size_t i = 0; i < MAX_CLIENTS; i++)
        {
            Client *client = &clients[i];
            if (client->fd == -1)
                continue;

            // Gửi hết dữ liệu chờ trước khi đọc lệnh tiếp theo.
            if (client->output_len != 0)
                FD_SET(client->fd, &write_fds);
            else
                FD_SET(client->fd, &read_fds);
            if (client->fd > max_fd)
                max_fd = client->fd;
        }

        struct timeval timeout;
        struct timeval *wait_time = NULL;
        if (wake_at != 0)
        {
            int64_t remaining = wake_at - monotonic_time();
            int64_t microseconds = remaining > 0 ? (remaining + 999) / 1000 : 0;
            timeout.tv_sec = microseconds / 1000000;
            timeout.tv_usec = microseconds % 1000000;
            wait_time = &timeout;
        }

        if (select(max_fd + 1, &read_fds, &write_fds, NULL, wait_time) == -1)
        {
            if (errno == EINTR)
                continue;
            write_log("ERROR", "event=SELECT_ERROR errno=%d", errno);
            perror("select");
            break;
        }

        for (size_t i = 0; i < MAX_CLIENTS; i++)
        {
            Client *client = &clients[i];
            if (client->fd == -1 || client->output_full)
                continue;
            if (FD_ISSET(client->fd, &write_fds))
            {
                if (!write_client(client, clients))
                    close_client(client);
            }
            else if (client->output_len == 0 && FD_ISSET(client->fd, &read_fds))
            {
                if (!read_client(client, clients))
                    close_client(client);
            }
        }

        if (FD_ISSET(listener, &read_fds))
            accept_client(listener, clients);
    }

    for (size_t i = 0; i < MAX_CLIENTS; i++)
    {
        if (clients[i].fd != -1)
            close_client(&clients[i]);
    }
    close(listener);
    write_log("INFO", "event=SERVER_STOPPED");
    close_log();
    return EXIT_FAILURE;
}
