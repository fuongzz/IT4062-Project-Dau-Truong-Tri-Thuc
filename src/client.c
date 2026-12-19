#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#define BUFFER_SIZE 1024

static int read_input(const char *prompt, char *input)
{
    while (1)
    {
        fputs(prompt, stdout);
        fflush(stdout);
        if (fgets(input, BUFFER_SIZE, stdin) == NULL)
            return 0;

        char *newline = strchr(input, '\n');
        if (newline != NULL)
        {
            *newline = '\0';
            return 1;
        }
        if (feof(stdin))
            return 1;

        int c;
        while ((c = getchar()) != '\n' && c != EOF)
        {
        }
        puts("Dữ liệu quá dài. Vui lòng nhập lại.");
    }
}

static int send_all(int client_socket, const char *command)
{
    size_t length = strlen(command);
    size_t sent = 0;

    while (sent < length)
    {
        ssize_t bytes_sent = send(client_socket, command + sent, length - sent, MSG_NOSIGNAL);
        if (bytes_sent < 0 && errno == EINTR)
            continue;
        if (bytes_sent <= 0)
            return 0;

        sent += (size_t)bytes_sent;
    }
    return 1;
}

static int read_line(int client_socket, char *buffer)
{
    for (size_t i = 0; i < BUFFER_SIZE; i++)
    {
        char c;
        ssize_t bytes_received;
        do
        {
            bytes_received = recv(client_socket, &c, 1, 0);
        } while (bytes_received < 0 && errno == EINTR);

        if (bytes_received <= 0 || c == '\0')
            return 0;
        if (c == '\n')
        {
            buffer[i] = '\0';
            return 1;
        }
        buffer[i] = c;
    }
    return 0;
}

static int valid_field(const char *text)
{
    return text[0] != '\0' && strpbrk(text, " \t\r\n\v\f") == NULL;
}

static void show_error(const char *response)
{
    if (strcmp(response, "400 INVALID_USERNAME") == 0)
        puts("Tên đăng nhập không hợp lệ.");
    else if (strcmp(response, "400 INVALID_PASSWORD") == 0)
        puts("Mật khẩu không đáp ứng quy tắc.");
    else if (strcmp(response, "401 INVALID_CREDENTIALS") == 0)
        puts("Tên đăng nhập hoặc mật khẩu không đúng.");
    else if (strcmp(response, "409 USERNAME_TAKEN") == 0)
        puts("Tên đăng nhập đã tồn tại.");
    else if (strcmp(response, "409 ALREADY_LOGGED_IN") == 0)
        puts("Tài khoản đã có phiên đăng nhập.");
    else if (strcmp(response, "500 SERVER_ERROR") == 0)
        puts("Không xử lý được dữ liệu tài khoản.");
    else
        printf("Máy chủ trả lời: %s\n", response);
}

static int send_credentials(int client_socket, int registering, char *username)
{
    puts(registering ? "\nĐĂNG KÝ" : "\nĐĂNG NHẬP");
    puts("Nhập /back để quay về menu chính.");
    if (registering)
        puts("Tên đăng nhập: 3–20 ký tự A–Z, a–z, 0–9, _.");
    if (!read_input("Tên đăng nhập: ", username) || strcmp(username, "/back") == 0)
        return 0;
    if (!valid_field(username))
    {
        puts("Tên đăng nhập không hợp lệ.");
        return 0;
    }

    char password[BUFFER_SIZE] = {0};
    char confirm[BUFFER_SIZE] = {0};
    char command[BUFFER_SIZE] = {0};
    int result = 0;
    if (registering)
        puts("Mật khẩu: 8–64 ký tự, có chữ hoa, chữ thường và chữ số.");
    if (!read_input("Mật khẩu: ", password) || strcmp(password, "/back") == 0)
        goto done;
    if (!valid_field(password))
    {
        puts("Mật khẩu không hợp lệ.");
        goto done;
    }
    if (registering)
    {
        if (!read_input("Xác nhận mật khẩu: ", confirm) || strcmp(confirm, "/back") == 0)
            goto done;
        if (strcmp(password, confirm) != 0)
        {
            puts("Mật khẩu xác nhận không khớp.");
            goto done;
        }
    }

    int length = snprintf(command, sizeof(command), "%s %s %s\n",
                          registering ? "REGISTER" : "LOGIN", username, password);
    if (length < 0 || (size_t)length >= sizeof(command))
        puts("Tên đăng nhập hoặc mật khẩu quá dài.");
    else
        result = send_all(client_socket, command) ? 1 : -1;

done:
    memset(password, 0, sizeof(password));
    memset(confirm, 0, sizeof(confirm));
    memset(command, 0, sizeof(command));
    return result;
}

static int run_client(int client_socket)
{
    int logged_in = 0;
    char choice[BUFFER_SIZE];
    char username[BUFFER_SIZE];
    char response[BUFFER_SIZE];

    while (1)
    {
        const char *menu = logged_in ? "\n1. Đăng xuất\nLựa chọn: "
                                     : "\nĐẤU TRƯỜNG TRI THỨC\n1. Đăng ký\n2. Đăng nhập\nLựa chọn: ";
        if (!read_input(menu, choice))
            return EXIT_SUCCESS;

        int option_one = strcmp(choice, "1") == 0;
        if (!option_one && (logged_in || strcmp(choice, "2") != 0))
        {
            puts(logged_in ? "Lựa chọn không hợp lệ. Vui lòng nhập 1." :
                             "Lựa chọn không hợp lệ. Vui lòng nhập 1 hoặc 2.");
            continue;
        }

        int result;
        if (logged_in)
            result = send_all(client_socket, "LOGOUT\n") ? 1 : -1;
        else
            result = send_credentials(client_socket, option_one, username);

        if (result == 0)
        {
            if (feof(stdin) || ferror(stdin))
                return EXIT_SUCCESS;
            continue;
        }
        if (result < 0 || !read_line(client_socket, response))
            break;

        if (strcmp(response, "200 OK") != 0)
        {
            show_error(response);
        }
        else if (logged_in)
        {
            logged_in = 0;
            puts("Đăng xuất thành công.");
        }
        else if (option_one)
        {
            puts("Đăng ký thành công! Vui lòng đăng nhập.");
        }
        else
        {
            logged_in = 1;
            printf("Đăng nhập thành công!\nChào mừng, %s!\n", username);
        }
    }

    fputs("Mất kết nối hoặc không đọc được phản hồi từ máy chủ.\n", stderr);
    return EXIT_FAILURE;
}

int main()
{
    int client_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (client_socket == -1)
    {
        perror("socket");
        return EXIT_FAILURE;
    }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(client_socket, (struct sockaddr *)&addr, sizeof(addr)) == -1)
    {
        perror("connect");
        close(client_socket);
        return EXIT_FAILURE;
    }

    int result = run_client(client_socket);
    close(client_socket);
    return result;
}
