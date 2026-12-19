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
    char lobby_event[BUFFER_SIZE + 64];
    int has_answered_selection;
} Client;

typedef enum
{
    WAITING,
    SELECTING,
    ROLES_ASSIGNED,
    GAME_FINISHED
} GamePhase;

typedef struct
{
    Client *players[MAX_CLIENTS];
    int player_count;
    GamePhase phase;
    unsigned int game_id;
    unsigned int round_id;
    int64_t deadline;
    QuestionBank questions;
    const Question *question;
    Client *main_player;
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

static void start_selection(int64_t now)
{
    lobby.phase = SELECTING;
    lobby.round_id++;
    lobby.deadline = now + SELECTION_SECONDS * NS_PER_SECOND;
    lobby.question = next_question(&lobby.questions);
    lobby.main_player = NULL;
    for (int i = 0; i < lobby.player_count; i++)
    {
        lobby.players[i]->has_answered_selection = 0;
    }
    notify_lobby();
}

static void retry_selection_if_needed(int64_t now)
{
    if (lobby.phase != SELECTING)
        return;

    if (now < lobby.deadline)
    {
        for (int i = 0; i < lobby.player_count; i++)
        {
            if (!lobby.players[i]->has_answered_selection)
                return;
        }
    }

    start_selection(now);
}

static void leave_lobby(Client *client)
{
    int index = find_player(client);
    if (index == -1)
        return;

    // Giữ thứ tự vào phòng. Người đầu tiên còn lại là chủ phòng.
    lobby.player_count--;
    for (int i = index; i < lobby.player_count; i++)
    {
        lobby.players[i] = lobby.players[i + 1];
    }
    lobby.players[lobby.player_count] = NULL;
    client->lobby_update_pending = 0;
    client->game_started_pending = 0;

    if (lobby.player_count == 0)
    {
        lobby.phase = WAITING;
        lobby.question = NULL;
        lobby.main_player = NULL;
        clear_questions(&lobby.questions);
    }
    else if (lobby.phase == WAITING)
        notify_lobby();
    else if (lobby.player_count == 1 && lobby.phase != GAME_FINISHED)
    {
        lobby.phase = GAME_FINISHED;
        lobby.main_player = NULL;
        notify_lobby();
    }
    else if (lobby.phase == SELECTING)
        retry_selection_if_needed(monotonic_time());
    else if (lobby.phase == ROLES_ASSIGNED && client == lobby.main_player)
        start_selection(monotonic_time());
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
    for (int i = 0; i < lobby.player_count; i++)
    {
        lobby.players[i]->game_started_pending = 1;
    }
    start_selection(monotonic_time());
    return "200 OK\n";
}

static const char *handle_answer(Client *client, const char *game, const char *round, const char *answer)
{
    if (client->account_id == 0)
        return "401 NOT_LOGGED_IN\n";
    if (find_player(client) == -1)
        return "409 NOT_IN_LOBBY\n";

    unsigned int game_id = parse_positive_id(game);
    unsigned int round_id = parse_positive_id(round);
    if (game_id == 0 || round_id == 0 || strlen(answer) != 1 || strchr("ABCD", answer[0]) == NULL)
        return "400 BAD_REQUEST\n";
    if (game_id != lobby.game_id || round_id != lobby.round_id)
        return "409 STALE_ROUND\n";
    if (lobby.phase != SELECTING)
        return "409 ROUND_CLOSED\n";

    int64_t now = monotonic_time();
    if (now >= lobby.deadline)
        return "409 ROUND_CLOSED\n";
    if (client->has_answered_selection)
        return "409 ALREADY_ANSWERED\n";

    client->has_answered_selection = 1;
    if (answer[0] == lobby.question->answer)
    {
        lobby.main_player = client;
        lobby.phase = ROLES_ASSIGNED;
        notify_lobby();
    }
    else
        retry_selection_if_needed(now);
    return "200 OK\n";
}

static void prepare_lobby_event(Client *client)
{
    if (client->response != NULL || !client->lobby_update_pending)
        return;

    const char *start = client->game_started_pending ? "GAME_STARTED\n" : "";
    if (lobby.phase == WAITING)
    {
        snprintf(client->lobby_event, sizeof(client->lobby_event), "LOBBY %d %s\n",
                 lobby.player_count, lobby.players[0] == client ? "HOST" : "PLAYER");
    }
    else if (lobby.phase == SELECTING)
    {
        const char *retry = lobby.round_id > 1 ? "SELECTION_RETRY\n" : "";
        snprintf(client->lobby_event, sizeof(client->lobby_event),
                 "%s%sQUESTION\t%u\t%u\t%u\t%d\t%s\n", start, retry,
                 lobby.game_id, lobby.round_id, lobby.question->id, SELECTION_SECONDS, lobby.question->fields);
    }
    else if (lobby.phase == ROLES_ASSIGNED)
    {
        snprintf(client->lobby_event, sizeof(client->lobby_event), "%sROLE %s %s\n", start,
                 client == lobby.main_player ? "MAIN" : "SECONDARY", lobby.main_player->username);
    }
    else
        snprintf(client->lobby_event, sizeof(client->lobby_event), "%sGAME_WON\n", start);

    client->response = client->lobby_event;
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
        if (lobby.phase == SELECTING)
            retry_selection_if_needed(monotonic_time());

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
        if (lobby.phase == SELECTING)
        {
            int64_t remaining = lobby.deadline - monotonic_time();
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
