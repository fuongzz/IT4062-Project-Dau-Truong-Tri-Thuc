#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static unsigned char replies[16384], output[32768];
static size_t reply_size, reply_offset, output_size;
static int pause_send = 1, pause_recv = 1;
static size_t receive_limit = 2;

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
#include "../src/server.c"
#undef main
#undef send
#undef recv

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

int main()
{
    char directory[] = "/tmp/dttt-test-server-XXXXXX";
    int original_cwd = open(".", O_RDONLY);
    assert(original_cwd >= 0);
    assert(mkdtemp(directory) != NULL);
    assert(chdir(directory) == 0);
    assert(accounts_init() == 0);

    test_commands();

    assert(unlink(ACCOUNT_FILE) == 0);
    assert(rmdir("data") == 0);
    assert(fchdir(original_cwd) == 0);
    assert(close(original_cwd) == 0);
    assert(rmdir(directory) == 0);
    puts("TẤT CẢ KIỂM THỬ MÁY CHỦ ĐỀU ĐẠT.");
    return 0;
}
