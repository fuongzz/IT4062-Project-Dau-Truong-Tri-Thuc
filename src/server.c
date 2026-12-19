#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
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
#define RESULT_BUFFER_SIZE 512
#define NS_PER_SECOND INT64_C(1000000000)

typedef struct
{
    int fd;
    unsigned int account_id;
    char username[USERNAME_MAX + 1];
    char input[BUFFER_SIZE];
    size_t input_len;
    int discard_until_newline;
    const char *response;
    size_t response_bytes_sent;
    int lobby_update_pending;
    int game_started_pending;
    char lobby_event[BUFFER_SIZE + RESULT_BUFFER_SIZE + 128];
    char pending_results[RESULT_BUFFER_SIZE];
    size_t pending_result_len;
    int result_buffer_full;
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
    PLAYING,
    GAME_FINISHED,
    GAME_WITHOUT_WINNER
} GamePhase;

typedef struct
{
    Client *players[MAX_CLIENTS];
    int player_count;
    GamePhase phase;
    unsigned int game_id;
    unsigned int round_id;
    int64_t deadline;
    int64_t secondary_deadline;
    unsigned int answer_order;
    int departed_secondary_points;
    int main_round_points;
    int main_skipped;
    int winner_score_cents;
    QuestionBank questions;
    const Question *question;
    Client *main_player;
    char main_username[USERNAME_MAX + 1];
    char winner_username[USERNAME_MAX + 1];
} Lobby;

static Lobby lobby;

static int find_player(const Client *client)
{
    for (int i = 0; i < lobby.player_count; i++)
    {
        if (lobby.players[i] == client)
            return i;
    }
    return -1;
}

static void notify_lobby(void)
{
    for (int i = 0; i < lobby.player_count; i++)
    {
        lobby.players[i]->lobby_update_pending = 1;
    }
}

static int64_t monotonic_time(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }
    return (int64_t)now.tv_sec * NS_PER_SECOND + now.tv_nsec;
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
    notify_lobby();
}

static void start_selection(int64_t now)
{
    lobby.phase = SELECTING;
    lobby.deadline = now + SELECTION_SECONDS * NS_PER_SECOND;
    lobby.main_player = NULL;
    open_question();
}

static void start_official_round(Client *main_player, int64_t now)
{
    lobby.phase = PLAYING;
    lobby.main_player = main_player;
    strcpy(lobby.main_username, main_player->username);
    lobby.secondary_deadline = now + SECONDARY_SECONDS * NS_PER_SECOND;
    lobby.deadline = now + MAIN_SECONDS * NS_PER_SECOND;
    lobby.departed_secondary_points = 0;
    lobby.main_round_points = main_player->score_cents;
    lobby.main_skipped = 0;
    open_question();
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
    size_t space_left = sizeof(client->pending_results) - client->pending_result_len;
    int length = snprintf(client->pending_results + client->pending_result_len, space_left,
                          "ROUND_RESULT %c %s %d %d\n", correct_answer, status, client->score_cents, gain);
    if (length < 0 || (size_t)length >= space_left)
    {
        client->result_buffer_full = 1;
        return;
    }
    client->pending_result_len += (size_t)length;
}

static int eliminate_player(Client *player, char correct_answer)
{
    int lost_points = player->score_cents;
    player->score_cents = 0;
    player->eliminated = 1;
    queue_round_result(player, correct_answer, player->answer == '\0' ? "TIMEOUT" : "WRONG", -lost_points);
    return lost_points;
}

static void finish_game(const Client *winner)
{
    lobby.phase = winner == NULL ? GAME_WITHOUT_WINNER : GAME_FINISHED;
    if (winner != NULL)
    {
        strcpy(lobby.winner_username, winner->username);
        lobby.winner_score_cents = winner->score_cents;
    }
    notify_lobby();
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
    int skipped = lobby.main_player != NULL && lobby.main_skipped;
    if (now < lobby.secondary_deadline && (skipped || !all_players_answered()))
        return;
    if (lobby.main_player != NULL && !skipped && lobby.main_player->answer == '\0' && now < lobby.deadline)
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

static void leave_lobby(Client *client)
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
    client->lobby_update_pending = 0;
    client->game_started_pending = 0;
    client->pending_result_len = 0;
    client->result_buffer_full = 0;

    if (lobby.player_count == 0)
    {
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
        lobby.phase = GAME_FINISHED;
        lobby.main_player = NULL;
        notify_lobby();
    }
    else if (lobby.phase == SELECTING)
        retry_selection_if_needed(monotonic_time());
    else if (client == lobby.main_player)
        lobby.main_player = NULL;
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
            client->lobby_update_pending = 1;
            return "200 OK\n";
        }
        if (lobby.player_count == MAX_CLIENTS)
            return "409 LOBBY_FULL\n";
        lobby.players[lobby.player_count++] = client;
        notify_lobby();
        return "200 OK\n";
    }

    if (index == -1)
        return "409 NOT_IN_LOBBY\n";
    if (strcmp(command, "LEAVE_GAME") == 0)
    {
        leave_lobby(client);
        return "200 OK\n";
    }

    if (index != 0)
        return "403 HOST_ONLY\n";
    if (lobby.player_count < 2)
        return "409 NOT_ENOUGH_PLAYERS\n";
    if (!load_questions(&lobby.questions))
        return "500 QUESTION_BANK_UNAVAILABLE\n";

    lobby.game_id++;
    lobby.round_id = 0;
    lobby.winner_score_cents = 0;
    for (int i = 0; i < lobby.player_count; i++)
    {
        lobby.players[i]->game_started_pending = 1;
        lobby.players[i]->score_cents = INITIAL_SCORE_CENTS;
        lobby.players[i]->skips_left = INITIAL_SKIPS;
        lobby.players[i]->eliminated = 0;
    }
    start_selection(monotonic_time());
    return "200 OK\n";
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

static int player_has_acted(const Client *client)
{
    return client->answer != '\0' || (client == lobby.main_player && lobby.main_skipped);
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
        answer_deadline = lobby.secondary_deadline;
    if (now >= answer_deadline)
        return "409 ROUND_CLOSED\n";
    if (player_has_acted(client))
        return "409 ALREADY_ANSWERED\n";

    client->answer = answer[0];
    // Vòng lặp xử lý tuần tự nên thứ tự này phân định cả các đáp án cùng thời điểm.
    client->answer_order = ++lobby.answer_order;
    if (lobby.phase == PLAYING)
        finish_round_if_ready(now);
    else if (client->answer == lobby.question->answer)
        start_official_round(client, now);
    else
        retry_selection_if_needed(now);
    return "200 OK\n";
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
    if (player_has_acted(client))
        return "409 ALREADY_ANSWERED\n";
    if (client->skips_left == 0)
        return "409 NO_SKIPS_LEFT\n";

    client->skips_left--;
    lobby.main_skipped = 1;
    finish_round_if_ready(now);
    return "200 OK\n";
}

static void prepare_lobby_event(Client *client)
{
    if (client->response != NULL || !client->lobby_update_pending)
        return;

    const char *start = client->game_started_pending ? "GAME_STARTED\n" : "";
    size_t prefix_len = strlen(start);
    memcpy(client->lobby_event, start, prefix_len);
    memcpy(client->lobby_event + prefix_len, client->pending_results, client->pending_result_len);
    prefix_len += client->pending_result_len;
    char *event = client->lobby_event + prefix_len;
    size_t space_left = sizeof(client->lobby_event) - prefix_len;
    event[0] = '\0';

    if (lobby.phase == WAITING)
    {
        snprintf(event, space_left, "LOBBY %d %s\n",
                 lobby.player_count, lobby.players[0] == client ? "HOST" : "PLAYER");
    }
    else if (lobby.phase == SELECTING)
    {
        const char *retry = lobby.round_id > 1 ? "SELECTION_RETRY\n" : "";
        snprintf(event, space_left,
                 "%sQUESTION\t%u\t%u\t%u\t%d\t%s\n", retry,
                 lobby.game_id, lobby.round_id, lobby.question->id, SELECTION_SECONDS, lobby.question->fields);
    }
    else if (lobby.phase == PLAYING && !client->eliminated)
    {
        int is_main = client == lobby.main_player;
        snprintf(event, space_left,
                 "ROLE %s %s\nPLAYER_STATE %d %d\nROUND_QUESTION\t%u\t%u\t%u\t%d\t%s\n",
                 is_main ? "MAIN" : "SECONDARY", lobby.main_username,
                 client->score_cents, client->skips_left, lobby.game_id, lobby.round_id, lobby.question->id,
                 is_main ? MAIN_SECONDS : SECONDARY_SECONDS, lobby.question->fields);
    }
    else if (lobby.phase == GAME_FINISHED)
    {
        if (lobby.winner_score_cents > 0)
            snprintf(event, space_left, "GAME_WON %s %d\n", lobby.winner_username, lobby.winner_score_cents);
        else
            snprintf(event, space_left, "GAME_WON\n");
    }
    else if (lobby.phase == GAME_WITHOUT_WINNER)
        snprintf(event, space_left, "GAME_NO_WINNER\n");

    if (client->lobby_event[0] != '\0')
        client->response = client->lobby_event;
    client->pending_result_len = 0;
    client->lobby_update_pending = 0;
    client->game_started_pending = 0;
}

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
        leave_lobby(client);
        client->account_id = 0;
        client->username[0] = '\0';
        return "200 OK\n";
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

static void process_next_line(Client *client, const Client *clients)
{
    char *newline = memchr(client->input, '\n', client->input_len);
    if (newline == NULL)
    {
        if (client->input_len == sizeof(client->input))
        {
            // Bỏ dòng quá dài cho tới khi gặp ký tự xuống dòng.
            sodium_memzero(client->input, client->input_len);
            client->input_len = 0;
            client->discard_until_newline = 1;
        }
        return;
    }

    size_t length = (size_t)(newline - client->input);
    if (client->discard_until_newline || memchr(client->input, '\0', length) != NULL)
    {
        client->response = "400 BAD_REQUEST\n";
    }
    else
    {
        *newline = '\0';
        client->response = handle_command(client, clients, client->input);
    }

    size_t consumed = length + 1;
    client->input_len -= consumed;
    memmove(client->input, client->input + consumed, client->input_len);
    sodium_memzero(client->input + client->input_len, consumed);
    client->discard_until_newline = 0;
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
        return is_temporary_io_error();
    if (bytes_received == 0)
        return 0;

    client->input_len += (size_t)bytes_received;
    process_next_line(client, clients);
    return 1;
}

static int write_client(Client *client, const Client *clients)
{
    size_t response_len = strlen(client->response);
    const char *pending = client->response + client->response_bytes_sent;
    size_t bytes_left = response_len - client->response_bytes_sent;
    ssize_t bytes_sent = send(client->fd, pending, bytes_left, MSG_NOSIGNAL);
    if (bytes_sent < 0)
        return is_temporary_io_error();
    if (bytes_sent == 0)
        return 0;

    client->response_bytes_sent += (size_t)bytes_sent;
    if (client->response_bytes_sent < response_len)
        return 1;

    client->response = NULL;
    client->response_bytes_sent = 0;
    // Dòng tiếp theo có thể đã nằm sẵn trong bộ đệm.
    if (!client->lobby_update_pending)
        process_next_line(client, clients);
    return 1;
}

static void close_client(Client *client)
{
    printf("Client %d disconnected.\n", client->fd);
    leave_lobby(client);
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
            perror("accept");
        return;
    }

    for (size_t i = 0; fd < FD_SETSIZE && i < MAX_CLIENTS; i++)
    {
        Client *client = &clients[i];
        if (client->fd != -1)
            continue;
        if (set_nonblocking(fd) == -1)
        {
            perror("fcntl");
            break;
        }
        client->fd = fd;
        printf("Client %d connected.\n", fd);
        return;
    }
    close(fd);
}

int main()
{
    if (accounts_init() != 0)
    {
        fprintf(stderr, "Không khởi tạo được libsodium hoặc data/accounts.tsv.\n");
        return EXIT_FAILURE;
    }

    int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == -1)
    {
        perror("socket");
        return EXIT_FAILURE;
    }
    if (listener >= FD_SETSIZE)
    {
        fprintf(stderr, "Socket máy chủ vượt giới hạn của select().\n");
        close(listener);
        return EXIT_FAILURE;
    }
    if (set_nonblocking(listener) == -1)
    {
        perror("fcntl");
        close(listener);
        return EXIT_FAILURE;
    }

    struct sockaddr_in server_addr = {0};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(8080);
    server_addr.sin_addr.s_addr = INADDR_ANY;

    int opt = 1;
    if (setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1)
    {
        perror("setsockopt");
        close(listener);
        return EXIT_FAILURE;
    }
    if (bind(listener, (struct sockaddr *)&server_addr, sizeof(server_addr)) == -1 ||
        listen(listener, MAX_CLIENTS) == -1)
    {
        perror("bind/listen");
        close(listener);
        return EXIT_FAILURE;
    }

    static Client clients[MAX_CLIENTS];
    for (size_t i = 0; i < MAX_CLIENTS; i++)
    {
        clients[i].fd = -1;
    }

    printf("Server is listening on port 8080...\n");
    while (1)
    {
        // Giới hạn số kết quả chờ ở các kết nối không đọc kịp.
        for (int i = 0; i < MAX_CLIENTS; i++)
        {
            if (clients[i].fd != -1 && clients[i].result_buffer_full)
                close_client(&clients[i]);
        }

        int64_t wake_at = 0;
        if (lobby.phase == SELECTING || lobby.phase == PLAYING)
        {
            int64_t now = monotonic_time();
            retry_selection_if_needed(now);
            finish_round_if_ready(now);
            if (lobby.phase == SELECTING)
                wake_at = lobby.deadline;
            else if (lobby.phase == PLAYING)
                wake_at = now < lobby.secondary_deadline ? lobby.secondary_deadline : lobby.deadline;
        }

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

            prepare_lobby_event(client);
            // Gửi hết phản hồi trước khi xử lý lệnh tiếp theo.
            if (client->response != NULL)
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
            perror("select");
            break;
        }

        for (size_t i = 0; i < MAX_CLIENTS; i++)
        {
            Client *client = &clients[i];
            if (client->fd == -1)
                continue;
            if (FD_ISSET(client->fd, &write_fds))
            {
                if (!write_client(client, clients))
                    close_client(client);
            }
            else if (FD_ISSET(client->fd, &read_fds))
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
    return EXIT_FAILURE;
}
