#include <assert.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static unsigned char incoming[4096], sent[4096];
static size_t incoming_size, incoming_offset, sent_size;
static int closed_count;

static int fake_socket(int domain, int type, int protocol)
{
    assert(domain == AF_INET && type == SOCK_STREAM && protocol == IPPROTO_TCP);
    return 42;
}

static int fake_connect(int fd, const struct sockaddr *address, socklen_t size)
{
    assert(fd == 42 && size == sizeof(struct sockaddr_in));
    const struct sockaddr_in *addr = (const struct sockaddr_in *)address;
    assert(addr->sin_family == AF_INET);
    assert(ntohs(addr->sin_port) == 8080);
    assert(addr->sin_addr.s_addr == htonl(INADDR_LOOPBACK));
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
#include "../src/client.c"
#undef main
#undef socket
#undef connect
#undef close
#undef send
#undef recv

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

int main()
{
    test_account_menu();
    test_show_question();
    puts("TẤT CẢ KIỂM THỬ MÁY KHÁCH ĐỀU ĐẠT.");
    return 0;
}
