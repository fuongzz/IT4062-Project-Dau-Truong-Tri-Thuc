#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static unsigned char replies[16384], output[32768];
static size_t reply_size, reply_offset, output_size;
static int pause_send = 1, pause_recv = 1;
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
#include "../src/server.c"
#undef main
#undef send
#undef recv
#undef clock_gettime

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
    char long_line[BUFFER_SIZE + 1];
    memset(long_line, 'x', sizeof(long_line));
    long_line[sizeof(long_line) - 1] = '\n';

    queue_input(commands, sizeof(commands) - 1);
    queue_input(long_line, sizeof(long_line));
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
    assert(reply_offset == 2 && client->input_len == 2 && client->response == NULL);
    receive_limit = BUFFER_SIZE;
    assert(read_client(client, clients) == 1);
    assert(client->response != NULL && client->input_len != 0);
    assert(write_client(client, clients) == 1);
    assert(output_size == 0 && client->response_bytes_sent == 0);

    int connected = 1;
    for (size_t attempts = 0; connected && attempts < sizeof(output); attempts++)
    {
        connected = client->response != NULL ? write_client(client, clients) :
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

static void expect_reply(Client *client, Client *clients, const char *request, const char *expected)
{
    char line[BUFFER_SIZE];
    snprintf(line, sizeof(line), "%s", request);
    assert(strcmp(handle_command(client, clients, line), expected) == 0);
}

static void expect_lobby_event(Client *client, const char *expected)
{
    prepare_lobby_event(client);
    assert(client->response != NULL && strcmp(client->response, expected) == 0);
    client->response = NULL;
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
    expect_lobby_event(an, "LOBBY 1 HOST\n");
    expect_reply(an, clients, "START_GAME", "409 NOT_ENOUGH_PLAYERS\n");
    expect_reply(binh, clients, "JOIN_GAME", "200 OK\n");

    an->response = "200 OK\n";
    prepare_lobby_event(an);
    assert(strcmp(an->response, "200 OK\n") == 0 && an->lobby_update_pending);
    an->response = NULL;
    expect_lobby_event(an, "LOBBY 2 HOST\n");
    expect_lobby_event(binh, "LOBBY 2 PLAYER\n");
    expect_reply(binh, clients, "START_GAME", "403 HOST_ONLY\n");

    an->fd = open("/dev/null", O_RDONLY);
    assert(an->fd >= 0);
    close_client(an);
    expect_lobby_event(binh, "LOBBY 1 HOST\n");
    expect_reply(chi, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(chi, clients, "LEAVE_GAME", "200 OK\n");
    expect_lobby_event(binh, "LOBBY 1 HOST\n");
    expect_reply(chi, clients, "JOIN_GAME", "200 OK\n");
    expect_reply(binh, clients, "START_GAME", "500 QUESTION_BANK_UNAVAILABLE\n");
    assert(lobby.phase == WAITING);
    write_question_file("1\t2 + 2 bằng bao nhiêu?\t3\t4\t5\t6\tE\n");
    expect_reply(binh, clients, "START_GAME", "500 QUESTION_BANK_UNAVAILABLE\n");
    write_question_file("1\t2 + 2 bằng bao nhiêu?\t3\t4\t5\t6\tB\n"
                        "1\t3 + 2 bằng bao nhiêu?\t3\t4\t5\t6\tC\n");
    expect_reply(binh, clients, "START_GAME", "500 QUESTION_BANK_UNAVAILABLE\n");
    write_question_file("1\t2 + 2 bằng bao nhiêu?\t3\t4\t5\t6\tB\r\n");
    expect_reply(binh, clients, "START_GAME", "200 OK\n");
    char opening[BUFFER_SIZE];
    snprintf(opening, sizeof(opening), "GAME_STARTED\nQUESTION\t%u\t1\t1\t%d\t2 + 2 bằng bao nhiêu?\t3\t4\t5\t6\n",
             lobby.game_id, SELECTION_SECONDS);
    expect_lobby_event(binh, opening);
    expect_lobby_event(chi, opening);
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
    expect_lobby_event(an, "LOBBY 100 HOST\n");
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
    assert(lobby.round_id == 3 && !an->has_answered_selection);

    expect_answer(an, clients, 3, 'A', "200 OK\n");
    fake_now++;
    expect_answer(chi, clients, 3, 'B', "200 OK\n");
    assert(lobby.phase == ROLES_ASSIGNED && lobby.main_player == chi && !binh->has_answered_selection);
    expect_lobby_event(chi, "GAME_STARTED\nROLE MAIN Chi123\n");
    expect_lobby_event(binh, "GAME_STARTED\nROLE SECONDARY Chi123\n");
    expect_answer(binh, clients, 3, 'B', "409 ROUND_CLOSED\n");

    expect_reply(chi, clients, "LOGOUT", "200 OK\n");
    assert(lobby.phase == SELECTING && lobby.round_id == 4);
    expect_reply(an, clients, "LOGOUT", "200 OK\n");
    assert(lobby.phase == GAME_FINISHED);
    expect_lobby_event(binh, "GAME_WON\n");
    expect_reply(binh, clients, "LOGOUT", "200 OK\n");
    assert(lobby.phase == WAITING);
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Hạn 30 giây, hỏi lại khi chưa ai đúng và chốt ngay khi có đáp án đúng đầu tiên.");
}

int main()
{
    char directory[] = "/tmp/dttt-test-server-XXXXXX";
    int original_cwd = open(".", O_RDONLY);
    assert(original_cwd >= 0);
    assert(mkdtemp(directory) != NULL);
    assert(chdir(directory) == 0);
    assert(accounts_init() == 0);

    test_commands();
    test_question_order();
    test_lobby();
    test_selection();

    assert(unlink(ACCOUNT_FILE) == 0);
    assert(rmdir("data") == 0);
    assert(fchdir(original_cwd) == 0);
    assert(close(original_cwd) == 0);
    assert(rmdir(directory) == 0);
    puts("TẤT CẢ KIỂM THỬ MÁY CHỦ ĐỀU ĐẠT.");
    return 0;
}
