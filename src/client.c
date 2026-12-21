#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/select.h>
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

// Trả 1 khi đủ dòng, 0 khi cần đọc tiếp và -1 khi kết nối kết thúc.
static int read_socket_line(int client_socket, char *buffer, size_t *length, int flags)
{
    while (*length < BUFFER_SIZE)
    {
        char c;
        ssize_t bytes_received;
        do
        {
            bytes_received = recv(client_socket, &c, 1, flags);
        } while (bytes_received < 0 && errno == EINTR);

        if (bytes_received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        if (bytes_received <= 0 || c == '\0')
            return -1;
        if (c == '\n')
        {
            buffer[*length] = '\0';
            *length = 0;
            return 1;
        }
        buffer[(*length)++] = c;
    }
    return -1;
}

static int read_line(int client_socket, char *buffer)
{
    size_t length = 0;
    return read_socket_line(client_socket, buffer, &length, 0) == 1;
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
    else if (strcmp(response, "409 NOT_ENOUGH_PLAYERS") == 0)
        puts("Cần ít nhất 2 người để bắt đầu.");
    else if (strcmp(response, "403 HOST_ONLY") == 0)
        puts("Chỉ chủ phòng mới có thể bắt đầu.");
    else if (strcmp(response, "409 LOBBY_FULL") == 0)
        puts("Phòng chờ đã đầy.");
    else if (strcmp(response, "409 GAME_IN_PROGRESS") == 0)
        puts("Cuộc thi đang diễn ra.");
    else if (strcmp(response, "500 QUESTION_BANK_UNAVAILABLE") == 0)
        puts("Không đọc được ngân hàng câu hỏi. Hãy kiểm tra questions.txt trên server.");
    else if (strcmp(response, "409 STALE_ROUND") == 0 || strcmp(response, "409 ROUND_CLOSED") == 0)
        puts("Lượt trả lời này đã kết thúc.");
    else if (strcmp(response, "409 ALREADY_ANSWERED") == 0)
        puts("Lựa chọn của bạn đã được ghi nhận.");
    else if (strcmp(response, "403 MAIN_ONLY") == 0)
        puts("Chỉ người chơi chính được bỏ qua câu hỏi.");
    else if (strcmp(response, "409 NO_SKIPS_LEFT") == 0)
        puts("Bạn đã hết quyền bỏ qua.");
    else if (strcmp(response, "409 PLAYER_ELIMINATED") == 0)
        puts("Bạn đã bị loại và có thể tiếp tục theo dõi cuộc thi.");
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

static void show_lobby(int player_count, int is_host)
{
    printf("\nPhòng chờ\nSố người: %d/100\n\n", player_count);
    if (is_host)
        fputs("1. Bắt đầu cuộc thi\n2. Rời phòng\n", stdout);
    else
        puts("1. Rời phòng");
    fputs("Lựa chọn: ", stdout);
    fflush(stdout);
}

static int show_question(char *line, unsigned int *game_id, unsigned int *round_id, int can_skip)
{
    char *fields[9];
    char *saveptr;
    char *type = strtok_r(line, "\t", &saveptr);
    if (type == NULL)
        return 0;
    for (int i = 0; i < 9; i++)
    {
        fields[i] = strtok_r(NULL, "\t", &saveptr);
        if (fields[i] == NULL)
            return 0;
    }
    if (strtok_r(NULL, "\t", &saveptr) != NULL)
        return 0;

    *game_id = (unsigned int)strtoul(fields[0], NULL, 10);
    *round_id = (unsigned int)strtoul(fields[1], NULL, 10);
    const char *heading = strcmp(type, "ROUND_QUESTION") == 0 ?
        "Câu hỏi lượt chính thức" : "Câu hỏi chọn người chơi chính";
    printf("\n%s\n%s\n", heading, fields[4]);
    for (int i = 0; i < 4; i++)
    {
        printf("%c. %s\n", 'A' + i, fields[i + 5]);
    }
    printf("Thời hạn của lượt: %s giây.\n", fields[3]);
    fputs(can_skip ? "Đáp án (A–D hoặc /skip): " : "Đáp án (A–D): ", stdout);
    fflush(stdout);
    return 1;
}

static int show_round_result(const char *line)
{
    char correct_answer, status[16];
    int score_cents, change;
    if (sscanf(line, "ROUND_RESULT %c %15s %d %d", &correct_answer, status, &score_cents, &change) != 4)
        return 0;

    printf("\nĐáp án đúng: %c.\n", correct_answer);
    if (strcmp(status, "SPECTATOR") == 0)
        return 1;

    if (strcmp(status, "MAIN") == 0 || strcmp(status, "CORRECT") == 0)
        puts("Bạn trả lời đúng.");
    else if (strcmp(status, "SKIPPED") == 0)
        puts("Bạn đã bỏ qua câu hỏi.");
    else if (strcmp(status, "TIMEOUT") == 0)
        puts("Bạn hết thời gian và bị loại khỏi cuộc thi.");
    else if (strcmp(status, "WRONG") == 0)
        puts("Bạn trả lời sai và bị loại khỏi cuộc thi.");

    printf("Điểm của bạn: %d,%02d", score_cents / 100, score_cents % 100);
    if (change != 0)
    {
        long long magnitude = change < 0 ? -(long long)change : change;
        printf(" (%c%lld,%02lld)", change < 0 ? '-' : '+', magnitude / 100, magnitude % 100);
    }
    puts(".");
    return 1;
}

static int run_lobby(int client_socket)
{
    enum { NONE, LEAVING, STARTING, ANSWERING, SKIPPING } pending = NONE;
    int player_count = 0;
    int is_host = 0;
    int started = 0;
    int answer_open = 0;
    int is_main = 0;
    int skips_left = 0;
    int can_skip = 0;
    unsigned int game_id = 0;
    unsigned int round_id = 0;
    unsigned int submitted_game = 0;
    unsigned int submitted_round = 0;
    char response[BUFFER_SIZE];
    size_t response_len = 0;
    char input[BUFFER_SIZE];
    size_t input_len = 0;
    int input_too_long = 0;

    if (client_socket >= FD_SETSIZE)
        return -1;

    while (1)
    {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(client_socket, &read_fds);
        if (player_count != 0 && pending == NONE)
            FD_SET(STDIN_FILENO, &read_fds);

        if (select(client_socket + 1, &read_fds, NULL, NULL, NULL) == -1)
        {
            if (errno == EINTR)
                continue;
            return -1;
        }

        if (FD_ISSET(client_socket, &read_fds))
        {
            int result = read_socket_line(client_socket, response, &response_len, MSG_DONTWAIT);
            if (result < 0)
                return -1;
            if (result == 1)
            {
                char role[8];
                char winner[21];
                int count;
                int score_cents;
                int official_question = strncmp(response, "ROUND_QUESTION\t", sizeof("ROUND_QUESTION\t") - 1) == 0;
                if (sscanf(response, "LOBBY %d %7s", &count, role) == 2)
                {
                    if (started)
                    {
                        started = 0;
                        answer_open = 0;
                        is_main = 0;
                        can_skip = 0;
                        if (input_len > 0)
                            input_too_long = 1;
                    }
                    player_count = count;
                    is_host = strcmp(role, "HOST") == 0;
                    if (pending == NONE)
                        show_lobby(player_count, is_host);
                }
                else if (strcmp(response, "GAME_STARTED") == 0)
                {
                    puts("\nCuộc thi đã bắt đầu");
                    fflush(stdout);
                    started = 1;
                    if (pending == STARTING)
                        pending = NONE;
                }
                else if (started &&
                         (official_question || strncmp(response, "QUESTION\t", sizeof("QUESTION\t") - 1) == 0))
                {
                    can_skip = official_question && is_main && skips_left > 0;
                    if (!show_question(response, &game_id, &round_id, can_skip))
                        return -1;
                    answer_open = 1;
                    // Bỏ phần nhập dở của câu cũ nếu đã đọc từ bàn phím.
                    if (input_len > 0)
                        input_too_long = 1;
                }
                else if (strcmp(response, "SELECTION_RETRY") == 0)
                {
                    puts("\nKhông có ai trả lời đúng. Chuyển sang câu hỏi chọn người chơi chính tiếp theo.");
                }
                else if (strncmp(response, "ROLE MAIN ", sizeof("ROLE MAIN ") - 1) == 0)
                {
                    puts("\nBạn là người chơi chính.");
                    is_main = 1;
                    answer_open = 0;
                }
                else if (strncmp(response, "ROLE SECONDARY ", sizeof("ROLE SECONDARY ") - 1) == 0)
                {
                    printf("\nBạn là người chơi phụ. Người chơi chính: %s.\n",
                           response + sizeof("ROLE SECONDARY ") - 1);
                    is_main = 0;
                    answer_open = 0;
                }
                else if (sscanf(response, "PLAYER_STATE %d %d", &score_cents, &skips_left) == 2)
                {
                    printf("Điểm của bạn: %d,%02d\nQuyền bỏ qua còn lại: %d\n",
                           score_cents / 100, score_cents % 100, skips_left);
                }
                else if (strncmp(response, "ROUND_RESULT ", sizeof("ROUND_RESULT ") - 1) == 0)
                {
                    if (!show_round_result(response))
                        return -1;
                    answer_open = 0;
                }
                else if (sscanf(response, "GAME_WON %20s %d", winner, &score_cents) == 2)
                {
                    printf("\nNgười chiến thắng: %s - %d,%02d điểm.\n",
                           winner, score_cents / 100, score_cents % 100);
                    answer_open = 0;
                }
                else if (strcmp(response, "GAME_WON") == 0)
                {
                    puts("\nBạn thắng vì là người chơi duy nhất còn lại.");
                    answer_open = 0;
                }
                else if (strcmp(response, "GAME_NO_WINNER") == 0)
                {
                    puts("\nCuộc thi kết thúc. Không có người chiến thắng.");
                    answer_open = 0;
                }
                else if (strcmp(response, "200 OK") == 0)
                {
                    if (pending == LEAVING)
                        return 1;
                    if (pending == ANSWERING || pending == SKIPPING)
                    {
                        if (pending == SKIPPING)
                        {
                            if (started && submitted_game == game_id && submitted_round == round_id)
                            {
                                skips_left--;
                                printf("Đã ghi nhận bỏ qua. Quyền bỏ qua còn lại: %d.\n", skips_left);
                            }
                            else
                                puts("Đã ghi nhận bỏ qua.");
                        }
                        else
                            puts("Đã ghi nhận câu trả lời.");
                        pending = NONE;
                        if (submitted_game == game_id && submitted_round == round_id)
                            answer_open = 0;
                        if (!started)
                            show_lobby(player_count, is_host);
                    }
                }
                else
                {
                    show_error(response);
                    if ((pending == ANSWERING || pending == SKIPPING) &&
                        submitted_game == game_id && submitted_round == round_id &&
                        (strcmp(response, "409 ROUND_CLOSED") == 0 ||
                         strcmp(response, "409 ALREADY_ANSWERED") == 0))
                        answer_open = 0;
                    pending = NONE;
                    if (!started)
                        show_lobby(player_count, is_host);
                }
                fflush(stdout);
                continue;
            }
        }

        if (!FD_ISSET(STDIN_FILENO, &read_fds))
            continue;

        int c = getchar();
        if (c == EOF)
            return 0;
        if (started && !answer_open)
        {
            if (c == '\n')
            {
                input_len = 0;
                input_too_long = 0;
            }
            continue;
        }
        if (c != '\n')
        {
            if (input_len < sizeof(input) - 1)
                input[input_len++] = (char)c;
            else
                input_too_long = 1;
            continue;
        }

        input[input_len] = '\0';
        if (started)
        {
            char command[64];
            char answer = input[0];
            if (answer >= 'a' && answer <= 'd')
                answer = (char)(answer - 'a' + 'A');
            if (!input_too_long && can_skip && strcmp(input, "/skip") == 0)
            {
                snprintf(command, sizeof(command), "SKIP %u %u\n", game_id, round_id);
                pending = SKIPPING;
            }
            else if (!input_too_long && input_len == 1 && answer >= 'A' && answer <= 'D')
            {
                snprintf(command, sizeof(command), "ANSWER %u %u %c\n", game_id, round_id, answer);
                pending = ANSWERING;
            }
            else
            {
                fputs(can_skip ? "Nhập một đáp án từ A đến D hoặc /skip: " :
                                  "Nhập một đáp án từ A đến D: ", stdout);
                fflush(stdout);
            }
            if (pending == ANSWERING || pending == SKIPPING)
            {
                if (!send_all(client_socket, command))
                    return -1;
                submitted_game = game_id;
                submitted_round = round_id;
            }
        }
        else if (!input_too_long && is_host && strcmp(input, "1") == 0)
            pending = STARTING;
        else if (!input_too_long && strcmp(input, is_host ? "2" : "1") == 0)
            pending = LEAVING;
        else
        {
            puts("Lựa chọn không hợp lệ.");
            show_lobby(player_count, is_host);
        }

        input_len = 0;
        input_too_long = 0;
        if ((pending == STARTING || pending == LEAVING) &&
            !send_all(client_socket, pending == STARTING ? "START_GAME\n" : "LEAVE_GAME\n"))
            return -1;
    }
}

static int run_client(int client_socket)
{
    int logged_in = 0;
    char choice[BUFFER_SIZE];
    char username[BUFFER_SIZE];
    char response[BUFFER_SIZE];

    while (1)
    {
        const char *menu = logged_in ? "\n1. Vào phòng chờ\n2. Đăng xuất\nLựa chọn: "
                                     : "\nĐẤU TRƯỜNG TRI THỨC\n1. Đăng ký\n2. Đăng nhập\nLựa chọn: ";
        if (!read_input(menu, choice))
            return EXIT_SUCCESS;

        int option_one = strcmp(choice, "1") == 0;
        if (!option_one && strcmp(choice, "2") != 0)
        {
            puts("Lựa chọn không hợp lệ. Vui lòng nhập 1 hoặc 2.");
            continue;
        }

        int result;
        if (logged_in)
            result = send_all(client_socket, option_one ? "JOIN_GAME\n" : "LOGOUT\n") ? 1 : -1;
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
        else if (logged_in && option_one)
        {
            result = run_lobby(client_socket);
            if (result == 0)
                return EXIT_SUCCESS;
            if (result < 0)
                break;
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

    // select() theo dõi stdin nên stdio không được đọc trước các dòng kế tiếp.
    setvbuf(stdin, NULL, _IONBF, 0);
    int result = run_client(client_socket);
    close(client_socket);
    return result;
}
