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
    assert(lobby.secondary_deadline == fake_now + 30 * NS_PER_SECOND);
    assert(lobby.deadline == fake_now + 60 * NS_PER_SECOND);
    char packet[BUFFER_SIZE + 128];
    snprintf(packet, sizeof(packet),
             "GAME_STARTED\nROLE MAIN Chi123\nPLAYER_STATE 1000 2\nROUND_QUESTION\t%u\t4\t%u\t60\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_lobby_event(chi, packet);
    snprintf(packet, sizeof(packet),
             "GAME_STARTED\nROLE SECONDARY Chi123\nPLAYER_STATE 1000 2\nROUND_QUESTION\t%u\t4\t%u\t30\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_lobby_event(binh, packet);

    expect_answer(binh, clients, 3, 'B', "409 STALE_ROUND\n");
    fake_now += 5 * NS_PER_SECOND;
    expect_answer(chi, clients, 4, 'B', "200 OK\n");
    expect_answer(chi, clients, 4, 'A', "409 ALREADY_ANSWERED\n");
    expect_answer(an, clients, 4, 'A', "200 OK\n");
    assert(lobby.phase == PLAYING);
    assert(fake_now < lobby.secondary_deadline);
    expect_answer(binh, clients, 4, 'B', "200 OK\n");
    assert(lobby.phase == PLAYING && lobby.round_id == 5);
    assert(lobby.main_player == chi && chi->score_cents == 2000 && binh->score_cents == 1000);
    assert(an->eliminated && an->score_cents == 0);
    expect_lobby_event(an, "GAME_STARTED\nROUND_RESULT B WRONG 0 -1000\n");
    snprintf(packet, sizeof(packet),
             "ROUND_RESULT B MAIN 2000 1000\nROLE MAIN Chi123\nPLAYER_STATE 2000 2\nROUND_QUESTION\t%u\t5\t%u\t60\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_lobby_event(chi, packet);
    snprintf(packet, sizeof(packet),
             "ROUND_RESULT B CORRECT 1000 0\nROLE SECONDARY Chi123\nPLAYER_STATE 1000 2\nROUND_QUESTION\t%u\t5\t%u\t30\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_lobby_event(binh, packet);
    expect_answer(chi, clients, 4, 'B', "409 STALE_ROUND\n");
    expect_answer(an, clients, 5, 'B', "409 PLAYER_ELIMINATED\n");
    finish_round_if_ready(fake_now + NS_PER_SECOND);
    assert(!chi->lobby_update_pending && !binh->lobby_update_pending);

    expect_answer(binh, clients, 5, 'B', "200 OK\n");
    expect_answer(chi, clients, 5, 'B', "200 OK\n");
    assert(lobby.phase == PLAYING && lobby.round_id == 6);
    assert(chi->score_cents == 2000 && binh->score_cents == 1000);

    fake_now = lobby.deadline - 1;
    expect_answer(chi, clients, 6, 'B', "200 OK\n");
    assert(lobby.phase == GAME_FINISHED && lobby.round_id == 6);
    assert(chi->score_cents == 3000 && binh->eliminated);
    expect_lobby_event(chi, "ROUND_RESULT B MAIN 2000 0\nROUND_RESULT B MAIN 3000 1000\n"
                            "GAME_WON Chi123 3000\n");
    expect_lobby_event(binh, "ROUND_RESULT B CORRECT 1000 0\nROUND_RESULT B TIMEOUT 0 -1000\n"
                             "GAME_WON Chi123 3000\n");
    expect_lobby_event(an, "ROUND_RESULT B SPECTATOR 0 0\nROUND_RESULT B SPECTATOR 0 0\n"
                           "GAME_WON Chi123 3000\n");
    expect_answer(chi, clients, 6, 'B', "409 ROUND_CLOSED\n");
    assert(chi->score_cents == 3000);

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

        if (scenario == MAIN_ANSWERS_EARLY)
        {
            fake_now = lobby.secondary_deadline - 1;
            expect_answer(main_player, clients, 2, 'A', "200 OK\n");
            assert(lobby.phase == PLAYING);
            fake_now++;
            finish_round_if_ready(fake_now);
        }
        else
        {
            fake_now = lobby.secondary_deadline;
            finish_round_if_ready(fake_now);
            assert(lobby.phase == PLAYING);
            expect_answer(secondary, clients, 2, 'B', "409 ROUND_CLOSED\n");

            fake_now = lobby.deadline - 1;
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
        assert(lobby.phase == GAME_WITHOUT_WINNER);
        expect_lobby_event(main_player, scenario == MAIN_TIMEOUT ?
            "GAME_STARTED\nROUND_RESULT B TIMEOUT 0 -1000\nGAME_NO_WINNER\n" :
            "GAME_STARTED\nROUND_RESULT B WRONG 0 -1000\nGAME_NO_WINNER\n");
        expect_lobby_event(secondary, "GAME_STARTED\nROUND_RESULT B TIMEOUT 0 -1000\nGAME_NO_WINNER\n");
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
    expect_lobby_event(an, "GAME_STARTED\nROUND_RESULT B WRONG 0 -1000\n");
    char packet[BUFFER_SIZE + 128];
    snprintf(packet, sizeof(packet),
             "GAME_STARTED\nROUND_RESULT B CORRECT 1334 334\nROLE MAIN Dung123\n"
             "PLAYER_STATE 1334 2\nROUND_QUESTION\t%u\t3\t%u\t60\t%s\n",
             lobby.game_id, lobby.question->id, lobby.question->fields);
    expect_lobby_event(dung, packet);

    expect_answer(dung, clients, 3, 'A', "200 OK\n");
    expect_answer(binh, clients, 3, 'B', "200 OK\n");
    expect_answer(chi, clients, 3, 'A', "200 OK\n");
    assert(lobby.phase == GAME_FINISHED && lobby.round_id == 3);
    assert(binh->score_cents == 2667 && dung->eliminated && chi->eliminated);
    expect_lobby_event(binh, "GAME_STARTED\nROUND_RESULT B CORRECT 1333 333\n"
                             "ROUND_RESULT B CORRECT 2667 1334\nGAME_WON Binh123 2667\n");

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
            expect_lobby_event(main_player, "GAME_STARTED\nROUND_RESULT B TIMEOUT 0 -1000\nGAME_WON Binh123 2000\n");
            expect_reply(main_player, clients, "LOGOUT", "200 OK\n");
        }
        assert(lobby.phase == GAME_FINISHED && secondary->score_cents == 2000);
        expect_lobby_event(secondary, "GAME_STARTED\nROUND_RESULT B CORRECT 2000 1000\nGAME_WON Binh123 2000\n");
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
    expect_skip(an, clients, 2, "200 OK\n");
    expect_skip(an, clients, 2, "409 ALREADY_ANSWERED\n");
    expect_answer(an, clients, 2, 'B', "409 ALREADY_ANSWERED\n");
    assert(an->skips_left == 1 && binh->skips_left == 2);

    expect_answer(chi, clients, 2, 'B', "200 OK\n");
    expect_answer(binh, clients, 2, 'B', "200 OK\n");
    expect_answer(dung, clients, 2, 'A', "200 OK\n");
    fake_now = lobby.secondary_deadline - 1;
    finish_round_if_ready(fake_now);
    assert(lobby.round_id == 2 && an->score_cents == 1001 && !dung->eliminated);
    fake_now++;
    finish_round_if_ready(fake_now);
    assert(lobby.round_id == 3 && lobby.main_player == an);
    assert(an->score_cents == 500 && an->skips_left == 1);
    assert(chi->score_cents == 1751 && binh->score_cents == 1750 && dung->eliminated);
    expect_lobby_event(dung, "GAME_STARTED\nROUND_RESULT B WRONG 0 -1000\n");

    expect_answer(an, clients, 3, 'B', "200 OK\n");
    expect_skip(an, clients, 3, "409 ALREADY_ANSWERED\n");
    expect_answer(binh, clients, 3, 'B', "200 OK\n");
    expect_answer(chi, clients, 3, 'B', "200 OK\n");
    assert(lobby.round_id == 4 && an->skips_left == 1);

    expect_answer(binh, clients, 4, 'B', "200 OK\n");
    expect_answer(chi, clients, 4, 'B', "200 OK\n");
    fake_now = lobby.secondary_deadline + 1;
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
    assert(lobby.phase == PLAYING);
    fake_now = lobby.secondary_deadline;
    finish_round_if_ready(fake_now);
    assert(lobby.phase == GAME_FINISHED && main_player->skips_left == 1 && secondary->eliminated);
    expect_lobby_event(main_player, "GAME_STARTED\nROUND_RESULT B SKIPPED 1000 0\n"
                                    "GAME_WON An123 1000\n");
    expect_lobby_event(secondary, "GAME_STARTED\nROUND_RESULT B WRONG 0 -1000\n"
                                   "GAME_WON An123 1000\n");
    expect_reply(main_player, clients, "LOGOUT", "200 OK\n");
    expect_reply(secondary, clients, "LOGOUT", "200 OK\n");
    assert(unlink(QUESTION_FILE) == 0);
    puts("ĐẠT: Không có người phụ đúng sau khi bỏ qua, người chính giữ nguyên điểm và thắng.");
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
    test_secondary_disconnect();
    test_official_deadlines();
    test_failed_main_redistribution();
    test_failed_main_single_survivor();
    test_skip_with_correct_players();
    test_skip_without_correct_players();

    assert(unlink(ACCOUNT_FILE) == 0);
    assert(rmdir("data") == 0);
    assert(fchdir(original_cwd) == 0);
    assert(close(original_cwd) == 0);
    assert(rmdir(directory) == 0);
    puts("TẤT CẢ KIỂM THỬ MÁY CHỦ ĐỀU ĐẠT.");
    return 0;
}
