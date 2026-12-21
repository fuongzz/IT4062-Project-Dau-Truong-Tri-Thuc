#include <assert.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

static unsigned char incoming[4096], sent[4096];
static size_t incoming_size, incoming_offset, sent_size;
static int closed_count;
static const char *select_events;
static int send_error;
static int recv_error;
static int socket_error, connect_error;

static int fake_select(int nfds, fd_set *readfds, fd_set *writefds,
                       fd_set *exceptfds, struct timeval *timeout)
{
    assert(nfds == 43 && writefds == NULL && exceptfds == NULL && timeout == NULL);
    assert(select_events != NULL && *select_events != '\0');
    char event = *select_events++;
    if (event == 'I' || event == 'E')
    {
        errno = event == 'I' ? EINTR : EIO;
        return -1;
    }
    int fd = event == 'R' ? 42 : STDIN_FILENO;
    assert((event == 'R' || event == 'K') && FD_ISSET(fd, readfds));
    FD_ZERO(readfds);
    FD_SET(fd, readfds);
    return 1;
}

static int fake_socket(int domain, int type, int protocol)
{
    assert(domain == AF_INET && type == SOCK_STREAM && protocol == IPPROTO_TCP);
    if (socket_error)
    {
        errno = EMFILE;
        return -1;
    }
    return 42;
}

static int fake_connect(int fd, const struct sockaddr *address, socklen_t size)
{
    assert(fd == 42 && size == sizeof(struct sockaddr_in));
    const struct sockaddr_in *addr = (const struct sockaddr_in *)address;
    assert(addr->sin_family == AF_INET);
    assert(ntohs(addr->sin_port) == 8080);
    assert(addr->sin_addr.s_addr == htonl(INADDR_LOOPBACK));
    if (connect_error)
    {
        errno = ECONNREFUSED;
        return -1;
    }
    return 0;
}

static int fake_close(int fd)
{
    assert(fd == 42);
    closed_count++;
    return 0;
}

static ssize_t fake_send(int fd, const void *buffer, size_t size, int flags)
{
    assert(fd == 42);
    (void)flags;
    if (send_error)
    {
        errno = send_error;
        send_error = 0;
        return -1;
    }
    if (size > 2)
        size = 2;
    assert(sent_size + size <= sizeof(sent));
    memcpy(sent + sent_size, buffer, size);
    sent_size += size;
    return (ssize_t)size;
}

static ssize_t fake_recv(int fd, void *buffer, size_t size, int flags)
{
    assert(fd == 42);
    (void)flags;
    if (recv_error)
    {
        errno = recv_error;
        recv_error = 0;
        return -1;
    }
    if (size > incoming_size - incoming_offset)
        size = incoming_size - incoming_offset;
    memcpy(buffer, incoming + incoming_offset, size);
    incoming_offset += size;
    return (ssize_t)size;
}

#define main client_main
#define socket fake_socket
#define connect fake_connect
#define close fake_close
#define send fake_send
#define recv fake_recv
#define select fake_select
#include "../src/client.c"
#undef main
#undef socket
#undef connect
#undef close
#undef send
#undef recv
#undef select

static FILE *keyboard, *screen;
static int saved_stdin, saved_stdout;

static void begin_console(const char *input)
{
    keyboard = tmpfile();
    screen = tmpfile();
    assert(keyboard != NULL && screen != NULL);
    assert(fputs(input, keyboard) >= 0);
    rewind(keyboard);
    assert(fflush(stdout) == 0);
    saved_stdin = dup(STDIN_FILENO);
    saved_stdout = dup(STDOUT_FILENO);
    assert(saved_stdin >= 0 && saved_stdout >= 0);
    assert(dup2(fileno(keyboard), STDIN_FILENO) >= 0);
    assert(dup2(fileno(screen), STDOUT_FILENO) >= 0);
    clearerr(stdin);
    incoming_size = incoming_offset = sent_size = 0;
    closed_count = 0;
    select_events = NULL;
    send_error = recv_error = 0;
    socket_error = connect_error = 0;
}

static void end_console(char *text, size_t size)
{
    assert(fflush(stdout) == 0);
    rewind(screen);
    size_t n = fread(text, 1, size - 1, screen);
    text[n] = '\0';
    assert(dup2(saved_stdin, STDIN_FILENO) >= 0);
    assert(dup2(saved_stdout, STDOUT_FILENO) >= 0);
    assert(close(saved_stdin) == 0);
    assert(close(saved_stdout) == 0);
    assert(fclose(keyboard) == 0);
    assert(fclose(screen) == 0);
    clearerr(stdin);
}

static void test_account_menu(void)
{
    char text[4096];
    begin_console("1\n/back\n"
                  "1\nDemo123\nAbcd1234\nWrong123\n"
                  "1\nDemo123\nAbcd1234\nAbcd1234\n"
                  "2\nDemo123\nWrong123\n"
                  "2\nDemo123\nAbcd1234\n"
                  "2\n");

    const char responses[] = "200 OK\n401 INVALID_CREDENTIALS\n200 OK\n200 OK\n";
    incoming_size = sizeof(responses) - 1;
    memcpy(incoming, responses, incoming_size);

    int result = client_main();
    end_console(text, sizeof(text));

    assert(result == EXIT_SUCCESS && closed_count == 1);
    assert(incoming_offset == incoming_size);
    assert(strstr(text, "Mật khẩu xác nhận không khớp.") != NULL);
    assert(strstr(text, "Đăng ký thành công!") != NULL);
    assert(strstr(text, "Tên đăng nhập hoặc mật khẩu không đúng.") != NULL);
    assert(strstr(text, "Chào mừng, Demo123!") != NULL);
    assert(strstr(text, "1. Vào phòng chờ") != NULL);
    assert(strstr(text, "2. Đăng xuất") != NULL);
    assert(strstr(text, "Đăng xuất thành công.") != NULL);

    const char commands[] = "REGISTER Demo123 Abcd1234\n"
                            "LOGIN Demo123 Wrong123\n"
                            "LOGIN Demo123 Abcd1234\n"
                            "LOGOUT\n";
    assert(sent_size == sizeof(commands) - 1);
    assert(memcmp(sent, commands, sent_size) == 0);
    puts("ĐẠT: Menu tại client, /back, xác nhận mật khẩu và gửi đủ từng lệnh.");
}

static void test_show_question(void)
{
    char text[4096];
    char line[] = "QUESTION\t2\t3\t11\t30\t2 + 2 bằng bao nhiêu?\t3\t4\t5\t6";
    unsigned int game_id, round_id;
    begin_console("");
    assert(show_question(line, &game_id, &round_id, 0));
    end_console(text, sizeof(text));
    assert(strstr(text, "Câu hỏi chọn người chơi chính\n2 + 2 bằng bao nhiêu?\n"
                        "A. 3\nB. 4\nC. 5\nD. 6\n") != NULL);
    assert(game_id == 2 && round_id == 3);

    char official[] = "ROUND_QUESTION\t2\t4\t12\t60\t3 + 2 bằng bao nhiêu?\t3\t4\t5\t6";
    begin_console("");
    assert(show_question(official, &game_id, &round_id, 1));
    end_console(text, sizeof(text));
    assert(strstr(text, "Câu hỏi lượt chính thức\n3 + 2 bằng bao nhiêu?\n") != NULL);
    assert(strstr(text, "Thời hạn của lượt: 60 giây.") != NULL);
    assert(strstr(text, "Đáp án (A–D hoặc /skip): ") != NULL);
    assert(game_id == 2 && round_id == 4);
    puts("ĐẠT: Hiển thị câu hỏi mở màn, câu hỏi lượt chính thức và thời hạn.");
}

static void set_responses(const char *responses, const char *events)
{
    incoming_size = strlen(responses);
    assert(incoming_size <= sizeof(incoming));
    memcpy(incoming, responses, incoming_size);
    select_events = events;
}

static void test_lobby_game(void)
{
    char text[8192];
    begin_console("1\nx\nb\n/skip\n");
    set_responses("LOBBY 2 HOST\n"
                  "200 OK\nGAME_STARTED\n"
                  "QUESTION\t1\t1\t11\t30\tCâu hỏi?\tA1\tB1\tC1\tD1\n"
                  "200 OK\nROLE MAIN An\nPLAYER_STATE 1000 2\n"
                  "ROUND_QUESTION\t1\t2\t12\t60\tCâu tiếp?\tA2\tB2\tC2\tD2\n"
                  "200 OK\nROUND_RESULT B SKIPPED 500 -500\nGAME_WON An 500\n",
                  "R" "KK" "RRR" "KKKK" "RRRR" "KKKKKK" "RRR" "K");
    assert(run_lobby(42) == 0);
    assert(*select_events == '\0');
    end_console(text, sizeof(text));
    assert(strstr(text, "Nhập một đáp án từ A đến D") != NULL);
    assert(strstr(text, "Đã ghi nhận câu trả lời.") != NULL);
    assert(strstr(text, "Đã ghi nhận bỏ qua. Quyền bỏ qua còn lại: 1.") != NULL);
    assert(strstr(text, "Bạn đã bỏ qua câu hỏi.") != NULL);
    assert(strstr(text, "Người chiến thắng: An - 5,00 điểm.") != NULL);
    const char commands[] = "START_GAME\nANSWER 1 1 B\nSKIP 1 2\n";
    assert(sent_size == sizeof(commands) - 1 && memcmp(sent, commands, sent_size) == 0);
}

static void test_lobby_leave_and_errors(void)
{
    char text[8192];
    begin_console("x\n1\n");
    set_responses("LOBBY 2 PLAYER\n200 OK\n", "R" "KK" "KK" "R");
    assert(run_lobby(42) == 1);
    end_console(text, sizeof(text));
    assert(strstr(text, "Lựa chọn không hợp lệ.") != NULL);
    assert(sent_size == strlen("LEAVE_GAME\n"));
    assert(memcmp(sent, "LEAVE_GAME\n", sent_size) == 0);

    begin_console("a\n");
    set_responses("LOBBY 2 PLAYER\nGAME_STARTED\nSELECTION_RETRY\n"
                  "ROLE SECONDARY An\nPLAYER_STATE 1000 2\n"
                  "ROUND_QUESTION\t2\t3\t12\t30\tCâu?\tA\tB\tC\tD\n"
                  "409 ROUND_CLOSED\nROUND_RESULT B TIMEOUT 0 -1000\nGAME_NO_WINNER\n",
                  "IRRRRRR" "KK" "RRR" "K");
    assert(run_lobby(42) == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Không có ai trả lời đúng.") != NULL);
    assert(strstr(text, "Bạn là người chơi phụ.") != NULL);
    assert(strstr(text, "Lượt trả lời này đã kết thúc.") != NULL);
    assert(strstr(text, "Bạn hết thời gian và bị loại") != NULL);
    assert(strstr(text, "Không có người chiến thắng.") != NULL);
    assert(sent_size == strlen("ANSWER 2 3 A\n"));
    assert(memcmp(sent, "ANSWER 2 3 A\n", sent_size) == 0);

    begin_console("");
    set_responses("LOBBY 1 HOST\nGAME_STARTED\nQUESTION\tbad\n", "RRR");
    assert(run_lobby(42) == -1);
    end_console(text, sizeof(text));
    assert(strstr(text, "Cuộc thi đã bắt đầu") != NULL);

    begin_console("");
    set_responses("LOBBY 1 HOST\n", "RE");
    assert(run_lobby(42) == -1);
    end_console(text, sizeof(text));
    assert(strstr(text, "Phòng chờ") != NULL);
}

static void test_client_io_and_messages(void)
{
    char text[8192], buffer[BUFFER_SIZE];
    size_t length = 0;
    begin_console("");
    send_error = EINTR;
    assert(send_all(42, "hello\n"));
    assert(sent_size == 6 && memcmp(sent, "hello\n", 6) == 0);
    send_error = EPIPE;
    assert(!send_all(42, "hello\n"));
    recv_error = EAGAIN;
    assert(read_socket_line(42, buffer, &length, MSG_DONTWAIT) == 0);
    recv_error = EINTR;
    memcpy(incoming, "ok\n", 3);
    incoming_size = 3;
    assert(read_socket_line(42, buffer, &length, 0) == 1);
    assert(strcmp(buffer, "ok") == 0);
    assert(read_socket_line(42, buffer, &length, 0) == -1);
    assert(run_lobby(FD_SETSIZE) == -1);

    const char *errors[] = {
        "400 INVALID_USERNAME", "400 INVALID_PASSWORD", "401 INVALID_CREDENTIALS",
        "409 USERNAME_TAKEN", "409 ALREADY_LOGGED_IN", "500 SERVER_ERROR",
        "409 NOT_ENOUGH_PLAYERS", "403 HOST_ONLY", "409 LOBBY_FULL",
        "409 GAME_IN_PROGRESS", "500 QUESTION_BANK_UNAVAILABLE", "409 STALE_ROUND",
        "409 ROUND_CLOSED", "409 ALREADY_ANSWERED", "403 MAIN_ONLY",
        "409 NO_SKIPS_LEFT", "409 PLAYER_ELIMINATED", "unexpected"
    };
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++)
        show_error(errors[i]);
    assert(show_round_result("ROUND_RESULT B MAIN 1500 500"));
    assert(show_round_result("ROUND_RESULT B CORRECT 1000 0"));
    assert(show_round_result("ROUND_RESULT B WRONG 0 -1000"));
    assert(show_round_result("ROUND_RESULT B SPECTATOR 0 0"));
    assert(!show_round_result("ROUND_RESULT broken"));
    end_console(text, sizeof(text));
    assert(strstr(text, "Bạn trả lời đúng.") != NULL);
    assert(strstr(text, "Bạn trả lời sai") != NULL);
    assert(strstr(text, "Máy chủ trả lời: unexpected") != NULL);
}

static void test_input_and_connection_errors(void)
{
    char text[8192], input[BUFFER_SIZE], username[BUFFER_SIZE];
    begin_console("bad name\n");
    assert(send_credentials(42, 0, username) == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Tên đăng nhập không hợp lệ.") != NULL);

    begin_console("Demo123\nbad password\n");
    assert(send_credentials(42, 0, username) == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Mật khẩu không hợp lệ.") != NULL);

    begin_console("Demo123\n/back\n");
    assert(send_credentials(42, 0, username) == 0);
    end_console(text, sizeof(text));
    assert(sent_size == 0);

    begin_console("Demo123\nAbcd1234\n/back\n");
    assert(send_credentials(42, 1, username) == 0);
    end_console(text, sizeof(text));
    assert(sent_size == 0);

    char long_input[BUFFER_SIZE + 32];
    memset(long_input, 'x', sizeof(long_input));
    memcpy(long_input + BUFFER_SIZE + 1, "\nok\n", 5);
    begin_console(long_input);
    assert(read_input(">", input) && strcmp(input, "ok") == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Dữ liệu quá dài.") != NULL);

    begin_console("");
    socket_error = 1;
    assert(client_main() == EXIT_FAILURE && closed_count == 0);
    socket_error = 0;
    connect_error = 1;
    assert(client_main() == EXIT_FAILURE && closed_count == 1);
    end_console(text, sizeof(text));
}

static void test_question_and_lobby_protocol_errors(void)
{
    char text[8192], buffer[BUFFER_SIZE];
    unsigned int game, round;
    char empty[] = "";
    char short_line[] = "QUESTION\t1\t2";
    char extra[] = "QUESTION\t1\t2\t3\t30\tQ\tA\tB\tC\tD\tE";
    assert(!show_question(empty, &game, &round, 0));
    assert(!show_question(short_line, &game, &round, 0));
    assert(!show_question(extra, &game, &round, 0));

    begin_console("");
    incoming[0] = '\0';
    incoming_size = 1;
    size_t length = 0;
    assert(read_socket_line(42, buffer, &length, 0) == -1);
    memset(incoming, 'x', BUFFER_SIZE);
    incoming_size = BUFFER_SIZE;
    incoming_offset = 0;
    assert(read_socket_line(42, buffer, &length, 0) == -1);
    end_console(text, sizeof(text));

    begin_console("1\n");
    set_responses("LOBBY 1 HOST\n409 NOT_ENOUGH_PLAYERS\n", "RKKRK");
    assert(run_lobby(42) == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Cần ít nhất 2 người") != NULL);
    assert(sent_size == strlen("START_GAME\n"));
    assert(memcmp(sent, "START_GAME\n", sent_size) == 0);

    begin_console("");
    set_responses("LOBBY 2 PLAYER\nGAME_STARTED\nROUND_RESULT broken\n", "RRR");
    assert(run_lobby(42) == -1);
    end_console(text, sizeof(text));

    begin_console("\n");
    set_responses("LOBBY 1 PLAYER\nGAME_STARTED\nGAME_WON\n", "RRRKK");
    assert(run_lobby(42) == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Bạn thắng vì là người chơi duy nhất") != NULL);
}

static void test_lobby_round_races(void)
{
    char text[8192];
    begin_console("A\n/skip\n");
    set_responses("LOBBY 2 HOST\nGAME_STARTED\nROLE MAIN An\nPLAYER_STATE 1000 2\n"
                  "ROUND_QUESTION\t1\t1\t11\t60\tCâu 1?\tA\tB\tC\tD\n"
                  "ROUND_QUESTION\t1\t2\t12\t60\tCâu 2?\tA\tB\tC\tD\n"
                  "200 OK\n200 OK\nGAME_WON An 1000\n",
                  "RRRRR" "KK" "RR" "KKKKKK" "RR" "K");
    assert(run_lobby(42) == 0);
    end_console(text, sizeof(text));
    const char commands[] = "ANSWER 1 1 A\nSKIP 1 2\n";
    assert(sent_size == sizeof(commands) - 1 && memcmp(sent, commands, sent_size) == 0);
    assert(strstr(text, "Đã ghi nhận câu trả lời.") != NULL);
    assert(strstr(text, "Đã ghi nhận bỏ qua. Quyền bỏ qua còn lại: 1.") != NULL);

    begin_console("A\nB\n");
    set_responses("LOBBY 2 PLAYER\nGAME_STARTED\n"
                  "QUESTION\t1\t1\t11\t30\tCâu 1?\tA\tB\tC\tD\n"
                  "QUESTION\t1\t2\t12\t30\tCâu 2?\tA\tB\tC\tD\n"
                  "200 OK\n",
                  "RRR" "K" "R" "K" "KK" "R" "K");
    assert(run_lobby(42) == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Nhập một đáp án từ A đến D") != NULL);
    assert(sent_size == strlen("ANSWER 1 2 B\n"));
    assert(memcmp(sent, "ANSWER 1 2 B\n", sent_size) == 0);

    begin_console("/skip\nB\n");
    set_responses("LOBBY 2 HOST\nGAME_STARTED\nROLE MAIN An\nPLAYER_STATE 1000 0\n"
                  "ROUND_QUESTION\t1\t1\t11\t60\tCâu hỏi?\tA\tB\tC\tD\n"
                  "409 ALREADY_ANSWERED\n",
                  "RRRRR" "KKKKKK" "KK" "R" "K");
    assert(run_lobby(42) == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Nhập một đáp án từ A đến D:") != NULL);
    assert(strstr(text, "Lựa chọn của bạn đã được ghi nhận.") != NULL);
    assert(sent_size == strlen("ANSWER 1 1 B\n"));
    assert(memcmp(sent, "ANSWER 1 1 B\n", sent_size) == 0);
}

static void test_client_join_and_send_errors(void)
{
    char text[8192], username[BUFFER_SIZE];
    begin_console("2\nDemo123\nAbcd1234\n1\n1\n");
    set_responses("200 OK\n200 OK\nLOBBY 2 PLAYER\n200 OK\n", "RKKR");
    assert(run_client(42) == EXIT_SUCCESS);
    end_console(text, sizeof(text));
    const char commands[] = "LOGIN Demo123 Abcd1234\nJOIN_GAME\nLEAVE_GAME\n";
    assert(sent_size == sizeof(commands) - 1 && memcmp(sent, commands, sent_size) == 0);

    begin_console("Demo123\nAbcd1234\n");
    send_error = EPIPE;
    assert(send_credentials(42, 0, username) == -1);
    end_console(text, sizeof(text));

    begin_console("1\n");
    set_responses("LOBBY 1 HOST\n", "RKK");
    send_error = EPIPE;
    assert(run_lobby(42) == -1);
    end_console(text, sizeof(text));

    begin_console("");
    set_responses("LOBBY 1 PLAYER\n", "R");
    recv_error = EAGAIN;
    select_events = "RRK";
    assert(run_lobby(42) == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Phòng chờ") != NULL);
}

static void test_client_unavailable_responses(void)
{
    char text[8192], username[BUFFER_SIZE], input[BUFFER_SIZE];
    begin_console("wrong\n2\nDemo123\nAbcd1234\n");
    assert(run_client(42) == EXIT_FAILURE);
    end_console(text, sizeof(text));
    assert(strstr(text, "Lựa chọn không hợp lệ.") != NULL);
    assert(sent_size == strlen("LOGIN Demo123 Abcd1234\n"));

    begin_console("2\nDemo123\nAbcd1234\n1\n");
    set_responses("200 OK\n200 OK\n", "R");
    assert(run_client(42) == EXIT_FAILURE);
    end_console(text, sizeof(text));
    assert(strstr(text, "Chào mừng, Demo123!") != NULL);

    begin_console("Demo123\n");
    assert(send_credentials(42, 0, username) == 0);
    end_console(text, sizeof(text));
    assert(sent_size == 0);

    begin_console("Demo123\nAbcd1234\n");
    assert(send_credentials(42, 1, username) == 0);
    end_console(text, sizeof(text));
    assert(sent_size == 0);

    begin_console("without-newline");
    assert(read_input(">", input) && strcmp(input, "without-newline") == 0);
    end_console(text, sizeof(text));

    char long_credentials[BUFFER_SIZE + 32];
    memset(long_credentials, 'u', BUFFER_SIZE - 2);
    strcpy(long_credentials + BUFFER_SIZE - 2, "\nAbcd1234\n");
    begin_console(long_credentials);
    assert(send_credentials(42, 0, username) == 0);
    end_console(text, sizeof(text));
    assert(strstr(text, "Tên đăng nhập hoặc mật khẩu quá dài.") != NULL);
    assert(sent_size == 0);
}

static void test_return_to_lobby(void)
{
    char text[8192];
    begin_console("1\n2\n");
    set_responses("LOBBY 2 HOST\nGAME_STARTED\nGAME_WON An 2000\nLOBBY 2 HOST\n"
                  "200 OK\nGAME_STARTED\nGAME_NO_WINNER\nLOBBY 2 HOST\n200 OK\n",
                  "RRRR" "KK" "RRRR" "KK" "R");
    assert(run_lobby(42) == 1);
    end_console(text, sizeof(text));
    const char commands[] = "START_GAME\nLEAVE_GAME\n";
    assert(sent_size == sizeof(commands) - 1 && memcmp(sent, commands, sent_size) == 0);
    assert(strstr(text, "Người chiến thắng: An - 20,00 điểm.") != NULL);
    assert(strstr(text, "Không có người chiến thắng.") != NULL);
    assert(strstr(text, "1. Bắt đầu cuộc thi\n2. Rời phòng") != NULL);

    begin_console("A\n1\n");
    set_responses("LOBBY 2 PLAYER\nGAME_STARTED\n"
                  "QUESTION\t1\t1\t11\t30\tCâu hỏi?\tA\tB\tC\tD\n"
                  "ROLE SECONDARY An\nPLAYER_STATE 1000 2\n"
                  "ROUND_QUESTION\t1\t2\t12\t30\tCâu tiếp?\tA\tB\tC\tD\n"
                  "ROUND_RESULT B TIMEOUT 0 -1000\nGAME_NO_WINNER\n"
                  "LOBBY 2 PLAYER\n409 PLAYER_ELIMINATED\n200 OK\n",
                  "RRRRRR" "KK" "RRRR" "KK" "R");
    assert(run_lobby(42) == 1);
    end_console(text, sizeof(text));
    const char player_commands[] = "ANSWER 1 2 A\nLEAVE_GAME\n";
    assert(sent_size == sizeof(player_commands) - 1 && memcmp(sent, player_commands, sent_size) == 0);
    assert(strstr(text, "Bạn hết thời gian và bị loại") != NULL);
    assert(strstr(text, "Bạn đã bị loại") != NULL);
    assert(strstr(text, "1. Rời phòng") != NULL);

    begin_console("1\n2\n");
    set_responses("LOBBY 2 HOST\nGAME_STARTED\n"
                  "QUESTION\t1\t1\t11\t30\tCâu hỏi?\tA\tB\tC\tD\n"
                  "GAME_WON An 1000\nLOBBY 2 HOST\n200 OK\n",
                  "RRR" "K" "RR" "K" "KK" "R");
    assert(run_lobby(42) == 1);
    end_console(text, sizeof(text));
    assert(strstr(text, "Lựa chọn không hợp lệ.") != NULL);
    assert(sent_size == strlen("LEAVE_GAME\n"));
    assert(memcmp(sent, "LEAVE_GAME\n", sent_size) == 0);
}

static void test_late_answer_after_new_game(void)
{
    char text[8192];
    begin_console("A\nB\n");
    set_responses("LOBBY 2 PLAYER\nGAME_STARTED\n"
                  "QUESTION\t1\t1\t11\t30\tCâu 1?\tA\tB\tC\tD\n"
                  "GAME_WON An 1000\nLOBBY 2 PLAYER\nGAME_STARTED\n"
                  "QUESTION\t2\t1\t12\t30\tCâu 2?\tA\tB\tC\tD\n"
                  "409 STALE_ROUND\n200 OK\n",
                  "RRR" "KK" "RRRRR" "KK" "R" "K");
    assert(run_lobby(42) == 0);
    end_console(text, sizeof(text));
    const char commands[] = "ANSWER 1 1 A\nANSWER 2 1 B\n";
    assert(sent_size == sizeof(commands) - 1 && memcmp(sent, commands, sent_size) == 0);
    assert(strstr(text, "Câu 2?") != NULL);
}

int main()
{
    test_account_menu();
    test_show_question();
    test_lobby_game();
    test_lobby_leave_and_errors();
    test_client_io_and_messages();
    test_input_and_connection_errors();
    test_question_and_lobby_protocol_errors();
    test_lobby_round_races();
    test_client_join_and_send_errors();
    test_client_unavailable_responses();
    test_return_to_lobby();
    test_late_answer_after_new_game();
    puts("TẤT CẢ KIỂM THỬ MÁY KHÁCH ĐỀU ĐẠT.");
    return 0;
}
