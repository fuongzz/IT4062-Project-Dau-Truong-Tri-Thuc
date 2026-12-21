#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum { REAL_IO, SOCKET_FAIL, SOCKET_LIMIT, FCNTL_GET_FAIL, FCNTL_SET_FAIL,
       SETSOCKOPT_FAIL, BIND_FAIL, LISTEN_FAIL, SERVER_LOOP };
static int socket_mode, select_step, server_client_read;
static int accept_error, accepted_fd = 43;

static int fake_socket(int domain, int type, int protocol)
{
    assert(domain == AF_INET && type == SOCK_STREAM && protocol == IPPROTO_TCP);
    if (socket_mode == SOCKET_FAIL)
    {
        errno = EMFILE;
        return -1;
    }
    return socket_mode == SOCKET_LIMIT ? FD_SETSIZE : 42;
}

static int fake_fcntl(int fd, int command, ...)
{
    int value = 0;
    if (command == F_SETFL)
    {
        va_list args;
        va_start(args, command);
        value = va_arg(args, int);
        va_end(args);
    }
    if (socket_mode == REAL_IO)
        return command == F_GETFL ? fcntl(fd, command) : fcntl(fd, command, value);
    if ((socket_mode == FCNTL_GET_FAIL && command == F_GETFL) ||
        (socket_mode == FCNTL_SET_FAIL && command == F_SETFL))
    {
        errno = EIO;
        return -1;
    }
    return 0;
}

static int fake_setsockopt(int fd, int level, int option, const void *value, socklen_t size)
{
    assert(fd == 42 && level == SOL_SOCKET && option == SO_REUSEADDR);
    assert(size == sizeof(int) && *(const int *)value == 1);
    if (socket_mode == SETSOCKOPT_FAIL)
    {
        errno = EIO;
        return -1;
    }
    return 0;
}

static int fake_bind(int fd, const struct sockaddr *address, socklen_t size)
{
    assert(fd == 42 && address != NULL && size == sizeof(struct sockaddr_in));
    if (socket_mode == BIND_FAIL)
    {
        errno = EADDRINUSE;
        return -1;
    }
    return 0;
}

static int fake_listen(int fd, int backlog)
{
    assert(fd == 42 && backlog == 100);
    if (socket_mode == LISTEN_FAIL)
    {
        errno = EIO;
        return -1;
    }
    return 0;
}

static int fake_accept(int fd, struct sockaddr *address, socklen_t *size)
{
    assert(fd == 42 && address == NULL && size == NULL);
    if (accept_error)
    {
        errno = accept_error;
        accept_error = 0;
        return -1;
    }
    return accepted_fd;
}

static int fake_close(int fd)
{
    if (socket_mode != REAL_IO && (fd == 42 || fd == 43 || fd == FD_SETSIZE))
        return 0;
    return close(fd);
}

static int fake_select(int nfds, fd_set *readfds, fd_set *writefds,
                       fd_set *exceptfds, struct timeval *timeout)
{
    assert(socket_mode == SERVER_LOOP && nfds <= 44 && exceptfds == NULL);
    (void)timeout;
    if (select_step++ == 0)
    {
        errno = EINTR;
        return -1;
    }
    int event_fd;
    int writable = FD_ISSET(43, writefds);
    if (select_step == 2)
        event_fd = 42;
    else if (writable)
        event_fd = 43;
    else if (!server_client_read && FD_ISSET(43, readfds))
    {
        event_fd = 43;
        server_client_read = 1;
    }
    else
    {
        errno = EIO;
        return -1;
    }
    FD_ZERO(readfds);
    FD_ZERO(writefds);
    FD_SET(event_fd, writable ? writefds : readfds);
    return 1;
}

static unsigned char replies[16384], output[32768];
static size_t reply_size, reply_offset, output_size;
static int pause_send = 1, pause_recv = 1;
static int send_errno, recv_errno;
static size_t receive_limit = 2;
static int64_t fake_now = INT64_C(1000000000);

static int fake_clock_gettime(clockid_t clock, struct timespec *now)
{
    assert(clock == CLOCK_MONOTONIC);
    now->tv_sec = fake_now / 1000000000;
    now->tv_nsec = fake_now % 1000000000;
    return 0;
}

static ssize_t fake_send(int fd, const void *buffer, size_t size, int flags)
{
    (void)fd;
    (void)flags;
    if (send_errno)
    {
        errno = send_errno;
        send_errno = 0;
        return -1;
    }
    if (pause_send)
    {
        pause_send = 0;
        errno = EAGAIN;
        return -1;
    }
    if (size > 7)
        size = 7;
    assert(output_size + size <= sizeof(output));
    memcpy(output + output_size, buffer, size);
    output_size += size;
    return (ssize_t)size;
}

static ssize_t fake_recv(int fd, void *buffer, size_t size, int flags)
{
    (void)fd;
    (void)flags;
    if (recv_errno)
    {
        errno = recv_errno;
        recv_errno = 0;
        return -1;
    }
    if (pause_recv)
    {
        pause_recv = 0;
        errno = EAGAIN;
        return -1;
    }
    if (size > receive_limit)
        size = receive_limit;
    if (size > reply_size - reply_offset)
        size = reply_size - reply_offset;
    memcpy(buffer, replies + reply_offset, size);
    reply_offset += size;
    return (ssize_t)size;
}

#define main server_main
#define send fake_send
#define recv fake_recv
#define clock_gettime fake_clock_gettime
#define socket fake_socket
#define fcntl fake_fcntl
#define setsockopt fake_setsockopt
#define bind fake_bind
#define listen fake_listen
#define accept fake_accept
#define close fake_close
#define select fake_select
#include "../src/server.c"
#undef main
#undef send
#undef recv
#undef clock_gettime
#undef socket
#undef fcntl
#undef setsockopt
#undef bind
#undef listen
#undef accept
#undef close
#undef select

static void queue_input(const void *data, size_t length)
{
    assert(length <= sizeof(replies) - reply_size);
    memcpy(replies + reply_size, data, length);
    reply_size += length;
}

static void test_commands(void)
{
    const char commands[] = "REGISTER Demo123 Abcd1234\n"
                            "REGISTER Demo123 Abcd1234\n"
                            "REGISTER Another123 invalid\n"
                            "LOGIN Demo123 Wrong123\n"
                            "LOGIN Demo123 Abcd1234\n"
                            "LOGOUT\r\n"
                            "LOGOUT\n"
                            "LOGIN Demo123 Abcd1234 extra\n";
    const char bad_bytes[] = "LOGOUT\0hidden\n";

    queue_input(commands, sizeof(commands) - 1);
    queue_input(bad_bytes, sizeof(bad_bytes) - 1);
    static const char login[] = "LOGIN Demo123 Abcd1234\n";
    queue_input(login, sizeof(login) - 1);

    static Client clients[MAX_CLIENTS];
    Client *client = &clients[0];
    client->fd = open("/dev/null", O_RDONLY);
    assert(client->fd >= 0);

    assert(read_client(client, clients) == 1);
    assert(reply_offset == 0 && client->input_len == 0);
    assert(read_client(client, clients) == 1);
    assert(reply_offset == 2 && client->input_len == 2 && client->output_len == 0);
    receive_limit = BUFFER_SIZE;
    assert(read_client(client, clients) == 1);
    assert(client->output_len != 0 && client->input_len != 0);
    assert(write_client(client, clients) == 1);
    assert(output_size == 0 && strcmp(client->output, "200 OK\n") == 0);

    int connected = 1;
    for (size_t attempts = 0; connected && attempts < sizeof(output); attempts++)
    {
        connected = client->output_len != 0 ? write_client(client, clients) :
                                               read_client(client, clients);
    }

    const char expected[] = "200 OK\n"
                            "409 USERNAME_TAKEN\n"
                            "400 INVALID_PASSWORD\n"
                            "401 INVALID_CREDENTIALS\n"
                            "200 OK\n"
                            "200 OK\n"
                            "401 NOT_LOGGED_IN\n"
                            "400 BAD_REQUEST\n"
                            "400 BAD_REQUEST\n"
                            "200 OK\n";
    assert(output_size == sizeof(expected) - 1);
    assert(memcmp(output, expected, output_size) == 0);
    assert(!connected && reply_offset == reply_size && client->account_id == 1);

    Client *other = &clients[1];
    char duplicate_login[] = "LOGIN Demo123 Abcd1234";
    assert(strcmp(handle_command(other, clients, duplicate_login), "409 ALREADY_LOGGED_IN\n") == 0);
    assert(other->account_id == 0);
    close_client(client);
    char retry_login[] = "LOGIN Demo123 Abcd1234";
    assert(strcmp(handle_command(other, clients, retry_login), "200 OK\n") == 0);
    assert(other->account_id == 1);

    puts("ĐẠT: Ghép/tách dòng TCP, phản hồi gửi thiếu byte, lệnh sai và quản lý phiên.");
}

static void test_line_limit(void)
{
    static Client clients[MAX_CLIENTS];
    Client *client = &clients[0];
    char line[BUFFER_SIZE + 1];
    memset(line, ' ', sizeof(line));
    memcpy(line, "LOGOUT", sizeof("LOGOUT") - 1);

    line[BUFFER_SIZE - 1] = '\n';
    queue_input(line, BUFFER_SIZE);
    assert(read_client(client, clients) == 1);
    assert(client->input_len == 0 && strcmp(client->output, "401 NOT_LOGGED_IN\n") == 0);
    while (client->output_len != 0)
    {
        assert(write_client(client, clients) == 1);
    }

    line[BUFFER_SIZE - 1] = ' ';
    line[BUFFER_SIZE] = '\n';
    queue_input(line, sizeof(line));
    receive_limit = BUFFER_SIZE / 2;
    assert(read_client(client, clients) == 1);
    assert(client->input_len == BUFFER_SIZE / 2 && client->output_len == 0);
    assert(read_client(client, clients) == 0);
    assert(client->input_len == BUFFER_SIZE && client->output_len == 0);
    assert(reply_offset + 1 == reply_size);
    puts("ĐẠT: Chấp nhận dòng đủ 1023 byte và đóng kết nối khi dòng vượt giới hạn.");
}

static void test_output_limit(void)
{
    Client client = {.score_cents = 1000};
    const char result[] = "ROUND_RESULT B CORRECT 1000 0\n";
    size_t line_len = sizeof(result) - 1;
    size_t count = (sizeof(client.output) - 1) / line_len;
    for (size_t i = 0; i < count; i++)
    {
        queue_round_result(&client, 'B', "CORRECT", 0);
    }
    assert(!client.output_full);
    queue_round_result(&client, 'B', "CORRECT", 0);
    assert(client.output_full);
    assert(client.output_len == count * line_len && strlen(client.output) == client.output_len);
    for (size_t i = 0; i < count; i++)
    {
        assert(memcmp(client.output + i * line_len, result, line_len) == 0);
    }
    puts("ĐẠT: Bộ đệm gửi đầy vẫn giữ nguyên các dòng hoàn chỉnh.");
}

static void expect_reply(Client *client, Client *clients, const char *request, const char *expected)
{
    char line[BUFFER_SIZE];
    snprintf(line, sizeof(line), "%s", request);
    size_t offset = client->output_len;
    size_t length = strlen(expected);
    dispatch_command(client, clients, line);
    assert(client->output_len >= offset + length);
    assert(memcmp(client->output + offset, expected, length) == 0);
    client->output_len -= length;
    memmove(client->output + offset, client->output + offset + length,
            client->output_len - offset + 1);
}

// Các kiểm thử chuyển trạng thái chỉ xét thông báo mới nhất rồi xả bộ đệm.
static void expect_latest_output(Client *client, const char *expected)
{
    size_t length = strlen(expected);
    assert(client->output_len >= length);
    assert(strcmp(client->output + client->output_len - length, expected) == 0);
    client->output_len = 0;
    client->output[0] = '\0';
}

static void write_question_file(const char *text)
{
    FILE *file = fopen(QUESTION_FILE, "w");
    assert(file != NULL);
    assert(fputs(text, file) >= 0);
    assert(fclose(file) == 0);
}

static void test_question_order(void)
{
    FILE *file = fopen(QUESTION_FILE, "w");
    assert(file != NULL);
    for (int i = 1; i <= 50; i++)
    {
        assert(fprintf(file, "%d\tCâu %d\tMột\tHai\tBa\tBốn\tB\n", i, i) > 0);
    }
    assert(fclose(file) == 0);

    QuestionBank bank = {0};
    assert(load_questions(&bank));
    assert(bank.count == 50);
    unsigned int previous_id = 0;
    for (int cycle = 0; cycle < 3; cycle++)
    {
        int seen[51] = {0};
        for (int i = 0; i < 50; i++)
        {
            const Question *question = next_question(&bank);
            assert(question != NULL && question->id >= 1 && question->id <= 50);
            assert(question->id != previous_id && !seen[question->id]);
            assert(question->answer == 'B');
            seen[question->id] = 1;
            previous_id = question->id;
        }
    }
    clear_questions(&bank);
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: 50 câu mỗi vòng, không lặp trong vòng và không trùng ở ranh giới hai vòng.");
}

static void test_invalid_questions(void)
{
    const char *invalid[] = {
        "", "0\tQ\tA\tB\tC\tD\tA\n",
        "-1\tQ\tA\tB\tC\tD\tA\n",
        "4294967296\tQ\tA\tB\tC\tD\tA\n",
        "1\t\tA\tB\tC\tD\tA\n",
        "1\tQ\tA\tB\tC\tD\n",
        "1\tQ\tA\tB\tC\tD\tAB\n",
        "1\tQ\tA\tB\tC\tD\tE\n",
        "1\tQ\tA\tB\tC\tD\tA\textra\n",
        "1\tQ\rwrong\tA\tB\tC\tD\tA\n"
    };
    QuestionBank bank = {0};
    assert(next_question(&bank) == NULL);
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
    {
        write_question_file(invalid[i]);
        assert(!load_questions(&bank));
        assert(bank.items == NULL && bank.count == 0);
    }
    FILE *file = fopen(QUESTION_FILE, "wb");
    assert(file != NULL);
    const char nul_line[] = "1\tQ\0hidden\tA\tB\tC\tD\tA\n";
    assert(fwrite(nul_line, 1, sizeof(nul_line) - 1, file) == sizeof(nul_line) - 1);
    assert(fclose(file) == 0);
    assert(!load_questions(&bank));

    char long_question[1100];
    memset(long_question, 'Q', sizeof(long_question));
    long_question[sizeof(long_question) - 1] = '\0';
    file = fopen(QUESTION_FILE, "w");
    assert(file != NULL);
    assert(fprintf(file, "1\t%s\tA\tB\tC\tD\tA\n", long_question) > 0);
    assert(fclose(file) == 0);
    assert(!load_questions(&bank));
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Từ chối câu hỏi thiếu trường, sai ID, đáp án và dữ liệu quá dài.");
}

static void test_lobby(void)
{
    static Client clients[MAX_CLIENTS];
    Client *an = &clients[0];
    Client *binh = &clients[1];
    Client *chi = &clients[2];

    expect_reply(an, clients, "JOIN_GAME", "401 NOT_LOGGED_IN\n");
    an->account_id = 1;
    binh->account_id = 2;
    chi->account_id = 3;

    expect_reply(an, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(an, clients, "JOIN_GAME", "200 OK\n");
    expect_latest_output(an, "LOBBY 1 HOST\nLOBBY 1 HOST\n");
    expect_reply(an, clients, "START_GAME", "409 NOT_ENOUGH_PLAYERS\n");
    expect_reply(binh, clients, "JOIN_GAME", "200 OK\n");

    expect_latest_output(an, "LOBBY 2 HOST\n");
    expect_latest_output(binh, "LOBBY 2 PLAYER\n");
    expect_reply(binh, clients, "START_GAME", "403 HOST_ONLY\n");

    an->fd = open("/dev/null", O_RDONLY);
    assert(an->fd >= 0);
    close_client(an);
    expect_latest_output(binh, "LOBBY 1 HOST\n");
    expect_reply(chi, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(chi, clients, "LEAVE_GAME", "200 OK\n");
    assert(strcmp(binh->output, "LOBBY 2 HOST\nLOBBY 1 HOST\n") == 0);
    expect_latest_output(binh, "LOBBY 2 HOST\nLOBBY 1 HOST\n");
    expect_reply(chi, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(binh, clients, "START_GAME", "500 QUESTION_BANK_UNAVAILABLE\n");
    assert(lobby.phase == WAITING);
    write_question_file("1\t2 + 2 bằng bao nhiêu?\t3\t4\t5\t6\tE\n");
    expect_reply(binh, clients, "START_GAME", "500 QUESTION_BANK_UNAVAILABLE\n");
    write_question_file("1\t2 + 2 bằng bao nhiêu?\t3\t4\t5\t6\tB\n"
                        "1\t3 + 2 bằng bao nhiêu?\t3\t4\t5\t6\tC\n");
    expect_reply(binh, clients, "START_GAME", "500 QUESTION_BANK_UNAVAILABLE\n");
    write_question_file("1\t2 + 2 bằng bao nhiêu?\t3\t4\t5\t6\tB\r\n");
    expect_latest_output(binh, "LOBBY 2 HOST\n");
    expect_latest_output(chi, "LOBBY 2 PLAYER\n");
    char start[] = "START_GAME";
    dispatch_command(binh, clients, start);

    char opening[BUFFER_SIZE];
    snprintf(opening, sizeof(opening),
             "200 OK\nGAME_STARTED\nQUESTION\t%u\t1\t1\t%d\t2 + 2 bằng bao nhiêu?\t3\t4\t5\t6\n",
             lobby.game_id, SELECTION_SECONDS);
    assert(strcmp(binh->output, opening) == 0);
    assert(strcmp(chi->output, opening + strlen("200 OK\n")) == 0);

    size_t sent_before_start = output_size;
    pause_send = 1;
    assert(write_client(binh, clients) == 1 && output_size == sent_before_start);
    while (binh->output_len != 0)
    {
        assert(write_client(binh, clients) == 1);
    }
    assert(output_size - sent_before_start == strlen(opening));
    assert(memcmp(output + sent_before_start, opening, strlen(opening)) == 0);
    expect_latest_output(chi, opening + strlen("200 OK\n"));
    assert(lobby.questions.items[0].answer == 'B');
    expect_reply(binh, clients, "START_GAME", "409 GAME_IN_PROGRESS\n");
    expect_reply(binh, clients, "LOGOUT", "200 OK\n");
    expect_reply(chi, clients, "LOGOUT", "200 OK\n");
    assert(lobby.player_count == 0 && lobby.phase == WAITING);
    assert(unlink(QUESTION_FILE) == 0);

    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        clients[i].account_id = (unsigned int)i + 1;
        expect_reply(&clients[i], clients, "JOIN_GAME", "200 OK\n");
    }
    Client extra = {.account_id = MAX_CLIENTS + 1};
    expect_reply(&extra, clients, "JOIN_GAME", "409 LOBBY_FULL\n");
    expect_latest_output(an, "LOBBY 100 HOST\n");
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        expect_reply(&clients[i], clients, "LEAVE_GAME", "200 OK\n");
    }
    assert(lobby.player_count == 0);

    puts("ĐẠT: Phòng chờ, chuyển chủ phòng, điều kiện bắt đầu và thông báo cho người chơi.");
}

static void expect_answer(Client *client, Client *clients, unsigned int round, char answer, const char *expected)
{
    char request[64];
    snprintf(request, sizeof(request), "ANSWER %u %u %c", lobby.game_id, round, answer);
    expect_reply(client, clients, request, expected);
}

static void expect_skip(Client *client, Client *clients, unsigned int round, const char *expected)
{
    char request[64];
    snprintf(request, sizeof(request), "SKIP %u %u", lobby.game_id, round);
    expect_reply(client, clients, request, expected);
}

static void test_selection(void)
{
    static Client clients[MAX_CLIENTS];
    Client *an = &clients[0];
    Client *binh = &clients[1];
    Client *chi = &clients[2];
    Client *other = &clients[3];
    strcpy(an->username, "An123");
    strcpy(binh->username, "Binh123");
    strcpy(chi->username, "Chi123");
    an->account_id = 1;
    binh->account_id = 2;
    chi->account_id = 3;
    other->account_id = 4;
    write_question_file("11\tCâu 1\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n"
                        "12\tCâu 2\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n");

    expect_reply(an, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(binh, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(chi, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(an, clients, "START_GAME", "200 OK\n");
    assert(lobby.phase == SELECTING && lobby.deadline == fake_now + SELECTION_SECONDS * NS_PER_SECOND);
    expect_answer(other, clients, 1, 'B', "409 NOT_IN_LOBBY\n");
    expect_answer(an, clients, 1, 'E', "400 BAD_REQUEST\n");

    fake_now = lobby.deadline - 1;
    retry_selection_if_needed(fake_now);
    assert(lobby.round_id == 1);
    fake_now++;
    expect_answer(an, clients, 1, 'B', "409 ROUND_CLOSED\n");
    retry_selection_if_needed(fake_now);
    assert(lobby.phase == SELECTING && lobby.round_id == 2);
    expect_answer(binh, clients, 1, 'B', "409 STALE_ROUND\n");

    expect_answer(an, clients, 2, 'A', "200 OK\n");
    expect_answer(an, clients, 2, 'B', "409 ALREADY_ANSWERED\n");
    expect_answer(binh, clients, 2, 'A', "200 OK\n");
    expect_answer(chi, clients, 2, 'A', "200 OK\n");
    assert(lobby.round_id == 3 && an->answer == '\0');

    expect_answer(an, clients, 3, 'A', "200 OK\n");
    unsigned int selection_question = lobby.question->id;
    fake_now++;
    expect_answer(chi, clients, 3, 'B', "200 OK\n");
    assert(lobby.phase == PLAYING && lobby.main_player == chi && lobby.round_id == 4);
    assert(lobby.question->id != selection_question);
    assert(chi->answer == '\0' && binh->answer == '\0' && an->answer == '\0');
    assert(chi->score_cents == 1000 && binh->score_cents == 1000);
    assert(chi->skips_left == 2 && binh->skips_left == 2);
    int64_t secondary_limit = fake_now + 30 * NS_PER_SECOND;
    assert(secondary_deadline() == secondary_limit);
    assert(lobby.deadline == fake_now + 60 * NS_PER_SECOND);
    char packet[BUFFER_SIZE + 128];
    snprintf(packet, sizeof(packet),
             "ROLE MAIN Chi123\nPLAYER_STATE 1000 2\nROUND_QUESTION\t%u\t4\t%u\t60\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_latest_output(chi, packet);
    snprintf(packet, sizeof(packet),
             "ROLE SECONDARY Chi123\nPLAYER_STATE 1000 2\nROUND_QUESTION\t%u\t4\t%u\t30\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_latest_output(binh, packet);

    expect_answer(binh, clients, 3, 'B', "409 STALE_ROUND\n");
    fake_now += 5 * NS_PER_SECOND;
    expect_answer(chi, clients, 4, 'B', "200 OK\n");
    expect_answer(chi, clients, 4, 'A', "409 ALREADY_ANSWERED\n");
    expect_answer(an, clients, 4, 'A', "200 OK\n");
    assert(lobby.phase == PLAYING);
    assert(fake_now < secondary_limit);
    expect_answer(binh, clients, 4, 'B', "200 OK\n");
    assert(lobby.phase == PLAYING && lobby.round_id == 5);
    assert(lobby.main_player == chi && chi->score_cents == 2000 && binh->score_cents == 1000);
    assert(an->eliminated && an->score_cents == 0);
    expect_latest_output(an, "ROUND_RESULT B WRONG 0 -1000\n");
    snprintf(packet, sizeof(packet),
             "ROUND_RESULT B MAIN 2000 1000\nROLE MAIN Chi123\nPLAYER_STATE 2000 2\nROUND_QUESTION\t%u\t5\t%u\t60\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_latest_output(chi, packet);
    snprintf(packet, sizeof(packet),
             "ROUND_RESULT B CORRECT 1000 0\nROLE SECONDARY Chi123\nPLAYER_STATE 1000 2\nROUND_QUESTION\t%u\t5\t%u\t30\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_latest_output(binh, packet);
    expect_answer(chi, clients, 4, 'B', "409 STALE_ROUND\n");
    expect_answer(an, clients, 5, 'B', "409 PLAYER_ELIMINATED\n");
    finish_round_if_ready(fake_now + NS_PER_SECOND);
    assert(chi->output_len == 0 && binh->output_len == 0);

    expect_answer(binh, clients, 5, 'B', "200 OK\n");
    expect_answer(chi, clients, 5, 'B', "200 OK\n");
    assert(lobby.phase == PLAYING && lobby.round_id == 6);
    assert(chi->score_cents == 2000 && binh->score_cents == 1000);

    fake_now = lobby.deadline - 1;
    expect_answer(chi, clients, 6, 'B', "200 OK\n");
    assert(lobby.phase == WAITING && lobby.round_id == 6);
    assert(chi->score_cents == 3000 && binh->eliminated);
    assert(strncmp(chi->output, "ROUND_RESULT B MAIN 2000 0\nROLE MAIN Chi123\n",
                   strlen("ROUND_RESULT B MAIN 2000 0\nROLE MAIN Chi123\n")) == 0);
    assert(strncmp(binh->output, "ROUND_RESULT B CORRECT 1000 0\nROLE SECONDARY Chi123\n",
                   strlen("ROUND_RESULT B CORRECT 1000 0\nROLE SECONDARY Chi123\n")) == 0);
    expect_latest_output(chi, "ROUND_RESULT B MAIN 3000 1000\nGAME_WON Chi123 3000\nLOBBY 3 PLAYER\n");
    expect_latest_output(binh, "ROUND_RESULT B TIMEOUT 0 -1000\nGAME_WON Chi123 3000\nLOBBY 3 PLAYER\n");
    expect_latest_output(an, "ROUND_RESULT B SPECTATOR 0 0\nROUND_RESULT B SPECTATOR 0 0\n"
                           "GAME_WON Chi123 3000\nLOBBY 3 HOST\n");
    expect_answer(chi, clients, 6, 'B', "409 ROUND_CLOSED\n");
    assert(chi->score_cents == 3000);

    unsigned int previous_game = lobby.game_id;
    expect_reply(an, clients, "START_GAME", "200 OK\n");
    assert(lobby.phase == SELECTING && lobby.game_id == previous_game + 1);
    assert(lobby.player_count == 3 && lobby.players[0] == an);
    for (int i = 0; i < 3; i++)
        assert(clients[i].score_cents == 1000 && clients[i].skips_left == 2 && !clients[i].eliminated);
    char stale[64];
    snprintf(stale, sizeof(stale), "ANSWER %u 6 B", previous_game);
    expect_reply(chi, clients, stale, "409 STALE_ROUND\n");

    expect_reply(chi, clients, "LOGOUT", "200 OK\n");
    expect_reply(an, clients, "LOGOUT", "200 OK\n");
    expect_reply(binh, clients, "LOGOUT", "200 OK\n");
    assert(lobby.phase == WAITING);
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Người chính đúng, cộng điểm, loại người phụ sai, chuyển câu và công bố người thắng.");
}

static void test_secondary_disconnect(void)
{
    static Client clients[MAX_CLIENTS];
    Client *main_player = &clients[0];
    Client *departing = &clients[1];
    Client *remaining = &clients[2];
    main_player->account_id = 1;
    departing->account_id = 2;
    remaining->account_id = 3;
    strcpy(main_player->username, "An123");
    write_question_file("11\tCâu 1\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n"
                        "12\tCâu 2\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n");

    expect_reply(main_player, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(departing, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(remaining, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(main_player, clients, "START_GAME", "200 OK\n");
    expect_answer(main_player, clients, 1, 'B', "200 OK\n");
    expect_answer(departing, clients, 2, 'B', "200 OK\n");
    departing->fd = open("/dev/null", O_RDONLY);
    assert(departing->fd >= 0);
    close_client(departing);
    expect_answer(main_player, clients, 2, 'B', "200 OK\n");
    expect_answer(remaining, clients, 2, 'B', "200 OK\n");
    assert(lobby.phase == PLAYING && lobby.round_id == 3);
    assert(main_player->score_cents == 2000 && remaining->score_cents == 1000);
    assert(lobby.departed_secondary_points == 0);

    expect_answer(remaining, clients, 3, 'B', "200 OK\n");
    expect_answer(main_player, clients, 3, 'B', "200 OK\n");
    assert(lobby.phase == PLAYING && main_player->score_cents == 2000);
    expect_reply(main_player, clients, "LOGOUT", "200 OK\n");
    expect_reply(remaining, clients, "LOGOUT", "200 OK\n");
    assert(lobby.phase == WAITING);
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Giữ điểm của người phụ mất kết nối để cộng đúng một lần, kể cả khi họ đã trả lời đúng.");
}

static void test_official_deadlines(void)
{
    static Client clients[MAX_CLIENTS];
    Client *main_player = &clients[0];
    Client *secondary = &clients[1];
    write_question_file("11\tCâu 1\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n"
                        "12\tCâu 2\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n");

    enum { MAIN_TIMEOUT, MAIN_ANSWERS_LATE, MAIN_ANSWERS_EARLY };
    for (int scenario = MAIN_TIMEOUT; scenario <= MAIN_ANSWERS_EARLY; scenario++)
    {
        main_player->account_id = 1;
        secondary->account_id = 2;
        expect_reply(main_player, clients, "JOIN_GAME", "200 OK\n");
        expect_reply(secondary, clients, "JOIN_GAME", "200 OK\n");
        expect_reply(main_player, clients, "START_GAME", "200 OK\n");
        expect_answer(main_player, clients, 1, 'B', "200 OK\n");
        int64_t secondary_limit = fake_now + 30 * NS_PER_SECOND;
        int64_t main_limit = fake_now + 60 * NS_PER_SECOND;

        if (scenario == MAIN_ANSWERS_EARLY)
        {
            fake_now = secondary_limit - 1;
            expect_answer(main_player, clients, 2, 'A', "200 OK\n");
            assert(lobby.phase == PLAYING);
            fake_now++;
            finish_round_if_ready(fake_now);
        }
        else
        {
            fake_now = secondary_limit;
            finish_round_if_ready(fake_now);
            assert(lobby.phase == PLAYING);
            expect_answer(secondary, clients, 2, 'B', "409 ROUND_CLOSED\n");

            fake_now = main_limit - 1;
            finish_round_if_ready(fake_now);
            assert(lobby.phase == PLAYING);
            if (scenario == MAIN_ANSWERS_LATE)
                expect_answer(main_player, clients, 2, 'A', "200 OK\n");
            else
            {
                fake_now++;
                expect_answer(main_player, clients, 2, 'B', "409 ROUND_CLOSED\n");
                finish_round_if_ready(fake_now);
            }
        }
        assert(lobby.phase == WAITING);
        expect_latest_output(main_player, scenario == MAIN_TIMEOUT ?
            "ROUND_RESULT B TIMEOUT 0 -1000\nGAME_NO_WINNER\nLOBBY 2 HOST\n" :
            "ROUND_RESULT B WRONG 0 -1000\nGAME_NO_WINNER\nLOBBY 2 HOST\n");
        expect_latest_output(secondary, "ROUND_RESULT B TIMEOUT 0 -1000\nGAME_NO_WINNER\nLOBBY 2 PLAYER\n");
        expect_reply(main_player, clients, "LOGOUT", "200 OK\n");
        expect_reply(secondary, clients, "LOGOUT", "200 OK\n");
        assert(lobby.phase == WAITING);
    }
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Từ chối người phụ ở giây 30, chấp nhận người chính trước giây 60 và tự chốt khi hết hạn.");
}

static void test_failed_main_redistribution(void)
{
    static Client clients[MAX_CLIENTS];
    Client *an = &clients[0];
    Client *binh = &clients[1];
    Client *chi = &clients[2];
    Client *dung = &clients[3];
    Client *giang = &clients[4];
    strcpy(binh->username, "Binh123");
    strcpy(dung->username, "Dung123");
    write_question_file("11\tCâu 1\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n"
                        "12\tCâu 2\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n");

    for (int i = 0; i < 5; i++)
    {
        clients[i].account_id = (unsigned int)i + 1;
        expect_reply(&clients[i], clients, "JOIN_GAME", "200 OK\n");
    }
    expect_reply(an, clients, "START_GAME", "200 OK\n");
    expect_answer(an, clients, 1, 'B', "200 OK\n");
    expect_answer(an, clients, 2, 'A', "200 OK\n");
    assert(lobby.phase == PLAYING);
    expect_answer(giang, clients, 2, 'A', "200 OK\n");
    // Cùng mốc đồng hồ, Dũng gửi trước dù đứng sau trong bảng client.
    expect_answer(dung, clients, 2, 'B', "200 OK\n");
    expect_answer(binh, clients, 2, 'B', "200 OK\n");
    expect_answer(chi, clients, 2, 'B', "200 OK\n");

    assert(lobby.phase == PLAYING && lobby.round_id == 3 && lobby.main_player == dung);
    assert(an->eliminated && an->score_cents == 0 && giang->eliminated && giang->score_cents == 0);
    assert(dung->score_cents == 1334 && binh->score_cents == 1333 && chi->score_cents == 1333);
    assert(dung->skips_left == 2 && dung->answer == '\0');
    expect_answer(an, clients, 3, 'B', "409 PLAYER_ELIMINATED\n");
    expect_answer(dung, clients, 2, 'B', "409 STALE_ROUND\n");
    expect_latest_output(an, "ROUND_RESULT B WRONG 0 -1000\n");
    char packet[BUFFER_SIZE + 128];
    snprintf(packet, sizeof(packet),
             "ROUND_RESULT B CORRECT 1334 334\nROLE MAIN Dung123\n"
             "PLAYER_STATE 1334 2\nROUND_QUESTION\t%u\t3\t%u\t60\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_latest_output(dung, packet);
    snprintf(packet, sizeof(packet),
             "ROUND_RESULT B CORRECT 1333 333\nROLE SECONDARY Dung123\n"
             "PLAYER_STATE 1333 2\nROUND_QUESTION\t%u\t3\t%u\t30\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_latest_output(binh, packet);

    expect_answer(dung, clients, 3, 'A', "200 OK\n");
    expect_answer(binh, clients, 3, 'B', "200 OK\n");
    expect_answer(chi, clients, 3, 'A', "200 OK\n");
    assert(lobby.phase == WAITING && lobby.round_id == 3);
    assert(binh->score_cents == 2667 && dung->eliminated && chi->eliminated);
    expect_latest_output(binh, "ROUND_RESULT B CORRECT 2667 1334\nGAME_WON Binh123 2667\nLOBBY 5 PLAYER\n");

    for (int i = 0; i < 5; i++)
    {
        expect_reply(&clients[i], clients, "LOGOUT", "200 OK\n");
    }
    assert(lobby.phase == WAITING);
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Chỉ chia quỹ điểm người chính, xử lý phần dư theo thứ tự nhận và đổi vai.");
}

static void test_failed_main_single_survivor(void)
{
    static Client clients[MAX_CLIENTS];
    Client *main_player = &clients[0];
    Client *secondary = &clients[1];
    write_question_file("11\tCâu 1\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n"
                        "12\tCâu 2\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n");

    for (int disconnect = 0; disconnect <= 1; disconnect++)
    {
        main_player->account_id = 1;
        secondary->account_id = 2;
        strcpy(secondary->username, "Binh123");
        expect_reply(main_player, clients, "JOIN_GAME", "200 OK\n");
        expect_reply(secondary, clients, "JOIN_GAME", "200 OK\n");
        expect_reply(main_player, clients, "START_GAME", "200 OK\n");
        expect_answer(main_player, clients, 1, 'B', "200 OK\n");
        if (disconnect)
        {
            expect_answer(main_player, clients, 2, 'B', "200 OK\n");
            main_player->fd = open("/dev/null", O_RDONLY);
            assert(main_player->fd >= 0);
            close_client(main_player);
        }
        expect_answer(secondary, clients, 2, 'B', "200 OK\n");
        if (!disconnect)
        {
            assert(lobby.phase == PLAYING);
            fake_now = lobby.deadline;
            finish_round_if_ready(fake_now);
            expect_latest_output(main_player, "ROUND_RESULT B TIMEOUT 0 -1000\nGAME_WON Binh123 2000\nLOBBY 2 HOST\n");
        }
        assert(lobby.phase == WAITING && secondary->score_cents == 2000);
        expect_latest_output(secondary, disconnect ?
            "ROUND_RESULT B CORRECT 2000 1000\nGAME_WON Binh123 2000\nLOBBY 1 HOST\n" :
            "ROUND_RESULT B CORRECT 2000 1000\nGAME_WON Binh123 2000\nLOBBY 2 PLAYER\n");
        if (!disconnect)
            expect_reply(main_player, clients, "LOGOUT", "200 OK\n");
        expect_reply(secondary, clients, "LOGOUT", "200 OK\n");
        assert(lobby.phase == WAITING);
    }
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Người phụ đúng duy nhất nhận toàn bộ quỹ và thắng khi người chính hết giờ hoặc mất kết nối.");
}

static void test_skip_with_correct_players(void)
{
    static Client clients[MAX_CLIENTS];
    Client *an = &clients[0];
    Client *binh = &clients[1];
    Client *chi = &clients[2];
    Client *dung = &clients[3];
    write_question_file("11\tCâu 1\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n"
                        "12\tCâu 2\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n");
    for (int i = 0; i < 4; i++)
    {
        clients[i].account_id = (unsigned int)i + 1;
        expect_reply(&clients[i], clients, "JOIN_GAME", "200 OK\n");
    }

    expect_reply(an, clients, "START_GAME", "200 OK\n");
    expect_skip(an, clients, 1, "403 MAIN_ONLY\n");
    an->score_cents = 1001;
    expect_answer(an, clients, 1, 'B', "200 OK\n");
    expect_skip(binh, clients, 2, "403 MAIN_ONLY\n");
    expect_skip(an, clients, 1, "409 STALE_ROUND\n");
    expect_answer(an, clients, 2, 'S', "400 BAD_REQUEST\n");
    expect_skip(an, clients, 2, "200 OK\n");
    expect_skip(an, clients, 2, "409 ALREADY_ANSWERED\n");
    expect_answer(an, clients, 2, 'B', "409 ALREADY_ANSWERED\n");
    assert(an->skips_left == 1 && binh->skips_left == 2);

    expect_answer(chi, clients, 2, 'B', "200 OK\n");
    expect_answer(binh, clients, 2, 'B', "200 OK\n");
    expect_answer(dung, clients, 2, 'A', "200 OK\n");
    assert(lobby.round_id == 3 && lobby.main_player == an);
    assert(an->score_cents == 500 && an->skips_left == 1 && an->answer == '\0');
    assert(chi->score_cents == 1751 && binh->score_cents == 1750 && dung->eliminated);
    expect_latest_output(dung, "ROUND_RESULT B WRONG 0 -1000\n");

    expect_answer(an, clients, 3, 'B', "200 OK\n");
    expect_skip(an, clients, 3, "409 ALREADY_ANSWERED\n");
    expect_answer(binh, clients, 3, 'B', "200 OK\n");
    expect_answer(chi, clients, 3, 'B', "200 OK\n");
    assert(lobby.round_id == 4 && an->skips_left == 1);

    expect_answer(binh, clients, 4, 'B', "200 OK\n");
    expect_answer(chi, clients, 4, 'B', "200 OK\n");
    expect_skip(an, clients, 4, "200 OK\n");
    assert(lobby.round_id == 5 && an->score_cents == 250 && an->skips_left == 0);
    expect_skip(an, clients, 5, "409 NO_SKIPS_LEFT\n");
    expect_answer(chi, clients, 5, 'B', "200 OK\n");
    expect_answer(binh, clients, 5, 'B', "200 OK\n");
    expect_answer(an, clients, 5, 'A', "200 OK\n");
    assert(lobby.main_player == chi && chi->skips_left == 2 && an->skips_left == 0);

    for (int i = 0; i < 4; i++)
    {
        expect_reply(&clients[i], clients, "LOGOUT", "200 OK\n");
    }
    an->account_id = 1;
    binh->account_id = 2;
    expect_reply(an, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(binh, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(an, clients, "START_GAME", "200 OK\n");
    assert(an->skips_left == 2);
    expect_answer(an, clients, 1, 'B', "200 OK\n");
    fake_now = lobby.deadline;
    expect_skip(an, clients, 2, "409 ROUND_CLOSED\n");
    assert(an->skips_left == 2);
    expect_reply(an, clients, "LOGOUT", "200 OK\n");
    expect_reply(binh, clients, "LOGOUT", "200 OK\n");
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Bỏ qua đúng vai trò và thời hạn, giữ lượt đã dùng, làm tròn điểm và chia phần dư.");
}

static void test_skip_without_correct_players(void)
{
    static Client clients[MAX_CLIENTS];
    Client *main_player = &clients[0];
    Client *secondary = &clients[1];
    main_player->account_id = 1;
    secondary->account_id = 2;
    strcpy(main_player->username, "An123");
    write_question_file("11\tCâu 1\tSai\tĐúng\tSai nữa\tSai tiếp\tB\n");

    expect_reply(main_player, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(secondary, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(main_player, clients, "START_GAME", "200 OK\n");
    expect_answer(main_player, clients, 1, 'B', "200 OK\n");
    expect_skip(main_player, clients, 2, "200 OK\n");
    expect_answer(secondary, clients, 2, 'A', "200 OK\n");
    assert(lobby.phase == WAITING && main_player->skips_left == 1 && secondary->eliminated);
    expect_latest_output(main_player, "ROUND_RESULT B SKIPPED 1000 0\n"
                                    "GAME_WON An123 1000\nLOBBY 2 HOST\n");
    expect_latest_output(secondary, "ROUND_RESULT B WRONG 0 -1000\n"
                                   "GAME_WON An123 1000\nLOBBY 2 PLAYER\n");
    expect_reply(main_player, clients, "LOGOUT", "200 OK\n");
    expect_reply(secondary, clients, "LOGOUT", "200 OK\n");
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Không có người phụ đúng sau khi bỏ qua, người chính giữ nguyên điểm và thắng.");
}

static void test_skip_waits_for_unanswered_players(void)
{
    static Client clients[MAX_CLIENTS];
    clients[0].account_id = 1;
    clients[1].account_id = 2;
    strcpy(clients[0].username, "An123");
    write_question_file("11\tCâu hỏi\tA\tB\tC\tD\tB\n");
    expect_reply(&clients[0], clients, "JOIN_GAME", "200 OK\n");
    expect_reply(&clients[1], clients, "JOIN_GAME", "200 OK\n");
    expect_reply(&clients[0], clients, "START_GAME", "200 OK\n");
    expect_answer(&clients[0], clients, 1, 'B', "200 OK\n");
    expect_skip(&clients[0], clients, 2, "200 OK\n");
    int64_t limit = secondary_deadline();
    fake_now = limit - 1;
    finish_round_if_ready(fake_now);
    assert(lobby.phase == PLAYING && lobby.round_id == 2);
    fake_now = limit;
    finish_round_if_ready(fake_now);
    assert(lobby.phase == WAITING && clients[1].eliminated);
    expect_latest_output(&clients[0], "ROUND_RESULT B SKIPPED 1000 0\nGAME_WON An123 1000\nLOBBY 2 HOST\n");
    expect_reply(&clients[0], clients, "LOGOUT", "200 OK\n");
    expect_reply(&clients[1], clients, "LOGOUT", "200 OK\n");

    clients[0].account_id = 1;
    clients[1].account_id = 2;
    strcpy(clients[0].username, "An123");
    expect_reply(&clients[0], clients, "JOIN_GAME", "200 OK\n");
    expect_reply(&clients[1], clients, "JOIN_GAME", "200 OK\n");
    expect_reply(&clients[0], clients, "START_GAME", "200 OK\n");
    expect_answer(&clients[0], clients, 1, 'B', "200 OK\n");
    fake_now = secondary_deadline() + 1;
    expect_skip(&clients[0], clients, 2, "200 OK\n");
    assert(lobby.phase == WAITING && clients[1].eliminated);
    expect_latest_output(&clients[0], "ROUND_RESULT B SKIPPED 1000 0\nGAME_WON An123 1000\nLOBBY 2 HOST\n");
    expect_reply(&clients[0], clients, "LOGOUT", "200 OK\n");
    expect_reply(&clients[1], clients, "LOGOUT", "200 OK\n");
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Bỏ qua vẫn chờ đến hạn nếu còn người phụ chưa trả lời.");
}

static void test_command_errors_and_selection_disconnect(void)
{
    static Client clients[MAX_CLIENTS];
    Client *first = &clients[0], *second = &clients[1], *third = &clients[2];
    const char *invalid[] = {
        "", "ANSWER", "ANSWER 1", "ANSWER 1 1", "ANSWER 1 1 A extra",
        "SKIP", "SKIP 1", "SKIP 1 1 extra", "LOGIN", "LOGIN user",
        "REGISTER", "UNKNOWN user password", "LOGOUT extra"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        expect_reply(first, clients, invalid[i], "400 BAD_REQUEST\n");
    expect_reply(first, clients, "ANSWER 1 1 A", "401 NOT_LOGGED_IN\n");
    expect_reply(first, clients, "REGISTER ab Abcd1234", "400 INVALID_USERNAME\n");
    expect_reply(first, clients, "REGISTER User123 invalid", "400 INVALID_PASSWORD\n");
    first->account_id = 1;
    second->account_id = 2;
    third->account_id = 3;
    expect_reply(first, clients, "LOGIN Demo123 Abcd1234", "409 ALREADY_LOGGED_IN\n");
    expect_reply(first, clients, "REGISTER User123 Abcd1234", "409 ALREADY_LOGGED_IN\n");
    expect_reply(first, clients, "ANSWER 1 1 A", "409 NOT_IN_LOBBY\n");
    expect_reply(first, clients, "LEAVE_GAME", "409 NOT_IN_LOBBY\n");
    write_question_file("11\tCâu hỏi\tA\tB\tC\tD\tB\n");
    expect_reply(first, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(second, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(third, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(first, clients, "START_GAME", "200 OK\n");
    expect_reply(first, clients, "ANSWER 0 1 A", "400 BAD_REQUEST\n");
    expect_reply(first, clients, "ANSWER 1 0 A", "400 BAD_REQUEST\n");
    expect_reply(first, clients, "ANSWER 999999 1 A", "409 STALE_ROUND\n");
    char invalid_answer[64];
    snprintf(invalid_answer, sizeof(invalid_answer), "ANSWER %u %u AB", lobby.game_id, lobby.round_id);
    expect_reply(first, clients, invalid_answer, "400 BAD_REQUEST\n");
    expect_reply(first, clients, "LOGOUT", "200 OK\n");
    assert(lobby.phase == SELECTING && lobby.player_count == 2);
    expect_reply(second, clients, "LOGOUT", "200 OK\n");
    assert(lobby.phase == WAITING && lobby.player_count == 1);
    expect_latest_output(third, "GAME_WON\nLOBBY 1 HOST\n");
    expect_reply(third, clients, "LOGOUT", "200 OK\n");
    assert(lobby.phase == WAITING);
    assert(unlink(QUESTION_FILE) == 0);

    assert(rename(ACCOUNT_FILE, "data/accounts.saved") == 0);
    expect_reply(first, clients, "LOGIN Demo123 Abcd1234", "500 SERVER_ERROR\n");
    expect_reply(first, clients, "REGISTER User123 Abcd1234", "500 SERVER_ERROR\n");
    assert(rename("data/accounts.saved", ACCOUNT_FILE) == 0);

    Client io = {0};
    recv_errno = EIO;
    assert(!read_client(&io, clients));
    recv_errno = EINTR;
    assert(read_client(&io, clients));
    strcpy(io.output, "test\n");
    io.output_len = strlen(io.output);
    send_errno = EPIPE;
    assert(!write_client(&io, clients));
    send_errno = EINTR;
    assert(write_client(&io, clients));
    puts("ĐẠT: Lệnh sai, mất kết nối vòng chọn và lỗi I/O.");
}

static void test_server_startup_and_loop(void)
{
    int failure_modes[] = {SOCKET_FAIL, SOCKET_LIMIT, FCNTL_GET_FAIL, FCNTL_SET_FAIL,
                           SETSOCKOPT_FAIL, BIND_FAIL, LISTEN_FAIL};
    for (size_t i = 0; i < sizeof(failure_modes) / sizeof(failure_modes[0]); i++)
    {
        socket_mode = failure_modes[i];
        assert(server_main() == EXIT_FAILURE);
    }

    socket_mode = SERVER_LOOP;
    select_step = server_client_read = 0;
    reply_size = reply_offset = output_size = 0;
    receive_limit = BUFFER_SIZE;
    pause_recv = 0;
    pause_send = 1;
    queue_input("LOGOUT\n", strlen("LOGOUT\n"));
    assert(server_main() == EXIT_FAILURE);
    assert(server_client_read);
    assert(output_size == strlen("401 NOT_LOGGED_IN\n"));
    assert(memcmp(output, "401 NOT_LOGGED_IN\n", output_size) == 0);
    assert(reply_offset == reply_size);
    socket_mode = REAL_IO;
    puts("ĐẠT: Lỗi khởi động và vòng lặp accept/đọc/ghi/đóng kết nối.");
}

static void test_accept_errors(void)
{
    static Client clients[MAX_CLIENTS];
    for (int i = 0; i < MAX_CLIENTS; i++)
        clients[i].fd = -1;
    socket_mode = SERVER_LOOP;
    accept_error = EAGAIN;
    accept_client(42, clients);
    accept_error = EIO;
    accept_client(42, clients);
    assert(clients[0].fd == -1);

    socket_mode = FCNTL_GET_FAIL;
    accept_client(42, clients);
    assert(clients[0].fd == -1);
    socket_mode = SERVER_LOOP;
    accepted_fd = FD_SETSIZE;
    accept_client(42, clients);
    assert(clients[0].fd == -1);
    accepted_fd = 43;
    for (int i = 0; i < MAX_CLIENTS; i++)
        clients[i].fd = 99;
    accept_client(42, clients);
    assert(clients[0].fd == 99);
    socket_mode = REAL_IO;
    puts("ĐẠT: Từ chối kết nối khi accept lỗi, hết chỗ hoặc fd không hợp lệ.");
}

static void test_log_events(void)
{
    assert(fflush(log_file) == 0);
    FILE *previous = fopen(LOG_FILE, "r");
    assert(previous != NULL);
    assert(fseek(previous, 0, SEEK_END) == 0);
    long length = ftell(previous);
    assert(length >= 0);
    rewind(previous);
    char *existing = malloc((size_t)length + 1);
    assert(existing != NULL);
    size_t existing_size = fread(existing, 1, (size_t)length, previous);
    assert(existing_size == (size_t)length && !ferror(previous));
    existing[existing_size] = '\0';
    assert(fclose(previous) == 0);
    assert(strstr(existing, "status=TIMEOUT") != NULL);
    assert(strstr(existing, "reason=LAST_PLAYER_SELECTION") != NULL);
    assert(strstr(existing, "event=RECV_ERROR") != NULL);
    assert(strstr(existing, "event=SEND_ERROR") != NULL);
    free(existing);

    assert(ftruncate(fileno(log_file), 0) == 0);
    static Client clients[MAX_CLIENTS];
    Client *first = &clients[0], *second = &clients[1], *third = &clients[2];
    first->connection_id = 900;
    second->connection_id = 901;
    third->connection_id = 902;
    second->account_id = 1001;
    third->account_id = 1002;
    expect_reply(first, clients, "REGISTER SamePass123 SamePass123", "200 OK\n");
    expect_reply(first, clients, "REGISTER Audit123 Secret123", "200 OK\n");
    expect_reply(first, clients, "LOGIN Audit123 Badpass123", "401 INVALID_CREDENTIALS\n");
    expect_reply(first, clients, "SecretPayload99 value value", "400 BAD_REQUEST\n");
    expect_reply(first, clients, "LOGIN Audit123 Secret123", "200 OK\n");
    unsigned int account_id = first->account_id;

    write_question_file("11\tCâu hỏi\tA\tB\tC\tD\tB\n");
    expect_reply(first, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(second, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(third, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(first, clients, "START_GAME", "200 OK\n");
    unsigned int game_id = lobby.game_id;
    expect_answer(first, clients, 1, 'B', "200 OK\n");
    expect_skip(first, clients, 2, "200 OK\n");
    expect_answer(second, clients, 2, 'B', "200 OK\n");
    expect_answer(third, clients, 2, 'A', "200 OK\n");
    expect_answer(first, clients, 3, 'A', "200 OK\n");
    expect_answer(second, clients, 3, 'A', "200 OK\n");
    assert(lobby.phase == WAITING);
    first->fd = open("/dev/null", O_RDONLY);
    assert(first->fd >= 0);
    close_client(first);
    expect_reply(second, clients, "LOGOUT", "200 OK\n");
    expect_reply(third, clients, "LOGOUT", "200 OK\n");
    assert(unlink(QUESTION_FILE) == 0);

    FILE *file = fopen(LOG_FILE, "r");
    assert(file != NULL);
    char contents[16384];
    size_t size = fread(contents, 1, sizeof(contents) - 1, file);
    assert(size < sizeof(contents) - 1 && !ferror(file));
    contents[size] = '\0';
    assert(fclose(file) == 0);
    assert(strstr(contents, "Secret123") == NULL);
    assert(strstr(contents, "Badpass123") == NULL);
    assert(strstr(contents, "SamePass123") == NULL);
    assert(strstr(contents, "SecretPayload99") == NULL);
    assert(strstr(contents, "$argon2") == NULL);
    assert(strstr(contents, "action=REGISTER connection=900 account=0") != NULL);
    assert(strstr(contents, "action=LOGIN connection=900 account=0") != NULL);
    assert(strstr(contents, "status=401 reason=INVALID_CREDENTIALS") != NULL);
    assert(strstr(contents, "action=UNKNOWN connection=900") != NULL);
    assert(strstr(contents, "event=HOST_CHANGED account=1001 connection=901") != NULL);
    assert(strstr(contents, "event=CONNECTION_CLOSED connection=900") != NULL);

    char expected[256];
    snprintf(expected, sizeof(expected), "event=GAME_STARTED game=%u", game_id);
    const char *started = strstr(contents, expected);
    snprintf(expected, sizeof(expected), "event=SELECTION_STARTED game=%u round=1", game_id);
    const char *selection = strstr(contents, expected);
    snprintf(expected, sizeof(expected), "event=ROUND_STARTED game=%u round=2", game_id);
    const char *round = strstr(contents, expected);
    snprintf(expected, sizeof(expected), "event=SKIP game=%u round=2 connection=900 account=%u", game_id, account_id);
    const char *skipped = strstr(contents, expected);
    snprintf(expected, sizeof(expected),
             "event=ROUND_RESULT game=%u round=2 connection=900 account=%u status=SKIPPED correct=B before=1000 change=-500 after=500",
             game_id, account_id);
    const char *result = strstr(contents, expected);
    snprintf(expected, sizeof(expected), "event=GAME_FINISHED game=%u round=3 outcome=NO_WINNER", game_id);
    const char *finished = strstr(contents, expected);
    assert(started && selection && round && skipped && result && finished);
    assert(started < selection && selection < round && round < skipped && skipped < result && result < finished);
    puts("ĐẠT: Log ghi đúng thứ tự, kết quả và không chứa mật khẩu hoặc lệnh thô.");
}

static void test_log_errors(void)
{
    FILE *errors = tmpfile();
    assert(errors != NULL);
    int saved_stderr = dup(STDERR_FILENO);
    assert(saved_stderr >= 0);
    assert(dup2(fileno(errors), STDERR_FILENO) >= 0);

    FILE *saved_log = log_file;
    log_file = fopen(ACCOUNT_FILE, "r");
    assert(log_file != NULL);
    assert(!write_log("INFO", "event=TEST"));
    assert(log_failed);
    close_log();
    log_file = saved_log;
    log_failed = 0;
    close_log();

    assert(rename(LOG_FILE, "data/server.saved") == 0);
    assert(mkdir(LOG_FILE, 0700) == 0);
    assert(!open_log());
    assert(rmdir(LOG_FILE) == 0);
    assert(rename("data/server.saved", LOG_FILE) == 0);
    assert(open_log());
    FILE *previous = fopen(LOG_FILE, "r");
    assert(previous != NULL);
    char first_line[256];
    assert(fgets(first_line, sizeof(first_line), previous) != NULL);
    assert(strstr(first_line, "event=COMMAND") != NULL);
    assert(fclose(previous) == 0);

    assert(fflush(stderr) == 0);
    assert(dup2(saved_stderr, STDERR_FILENO) >= 0);
    assert(close(saved_stderr) == 0);
    rewind(errors);
    char messages[512];
    size_t size = fread(messages, 1, sizeof(messages) - 1, errors);
    messages[size] = '\0';
    assert(fclose(errors) == 0);
    assert(strstr(messages, "Không ghi được data/server.log") != NULL);
    assert(strstr(messages, "data/server.log:") != NULL);
    puts("ĐẠT: Lỗi mở và ghi log được thông báo.");
}

int main()
{
    char directory[] = "/tmp/dttt-test-server-XXXXXX";
    int original_cwd = open(".", O_RDONLY);
    assert(original_cwd >= 0);
    assert(mkdtemp(directory) != NULL);
    assert(chdir(directory) == 0);
    assert(accounts_init() == 0);
    assert(open_log());

    test_commands();
    test_line_limit();
    test_output_limit();
    test_question_order();
    test_invalid_questions();
    test_lobby();
    test_selection();
    test_secondary_disconnect();
    test_official_deadlines();
    test_failed_main_redistribution();
    test_failed_main_single_survivor();
    test_skip_with_correct_players();
    test_skip_without_correct_players();
    test_skip_waits_for_unanswered_players();
    test_command_errors_and_selection_disconnect();
    test_accept_errors();
    test_log_events();
    test_log_errors();
    test_server_startup_and_loop();

    close_log();
    assert(unlink(LOG_FILE) == 0);
    assert(unlink(ACCOUNT_FILE) == 0);
    assert(rmdir("data") == 0);
    assert(fchdir(original_cwd) == 0);
    assert(close(original_cwd) == 0);
    assert(rmdir(directory) == 0);
    puts("TẤT CẢ KIỂM THỬ MÁY CHỦ ĐỀU ĐẠT.");
    return 0;
}
