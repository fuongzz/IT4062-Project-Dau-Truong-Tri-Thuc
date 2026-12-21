#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAX_BOTS 200

static int64_t now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static int open_socket(int rcvbuf)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        perror("socket");
        exit(1);
    }
    if (rcvbuf > 0)
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0)
    {
        perror("connect");
        exit(1);
    }
    return fd;
}

static int connect_server(void)
{
    return open_socket(0);
}

static long request(int fd, const char *line, char *reply, size_t cap)
{
    int64_t start = now_ns();
    send(fd, line, strlen(line), 0);
    size_t len = 0;
    while (len + 1 < cap)
    {
        ssize_t n = recv(fd, reply + len, 1, 0);
        if (n <= 0)
        {
            fprintf(stderr, "server dong ket noi\n");
            exit(1);
        }
        if (reply[len++] == '\n')
            break;
    }
    reply[len] = '\0';
    return (long)((now_ns() - start) / 1000);
}

static void login_or_die(int fd, int account)
{
    char line[64];
    char reply[256];
    snprintf(line, sizeof line, "LOGIN load_%03d Load12345\n", account);
    request(fd, line, reply, sizeof reply);
    if (strncmp(reply, "200", 3) != 0)
    {
        fprintf(stderr, "load_%03d LOGIN loi: %s", account, reply);
        exit(1);
    }
}

static int cmp_long(const void *a, const void *b)
{
    long x = *(const long *)a, y = *(const long *)b;
    return (x > y) - (x < y);
}

static void setup_accounts(int count)
{
    int fd = connect_server();
    char line[64];
    char reply[256];
    int created = 0;
    int existed = 0;
    int64_t start = now_ns();

    for (int i = 0; i < count; i++)
    {
        snprintf(line, sizeof line, "REGISTER load_%03d Load12345\n", i);
        request(fd, line, reply, sizeof reply);
        if (strncmp(reply, "200", 3) == 0)
            created++;
        else if (strncmp(reply, "409", 3) == 0)
            existed++;
        else
            printf("load_%03d: %s", i, reply);
    }

    printf("Tao moi %d, da co %d, tong thoi gian %.2f s\n",
           created, existed, (now_ns() - start) / 1e9);
    close(fd);
}

static void run_baseline(void)
{
    int fd = connect_server();
    char reply[256];

    for (int i = 0; i < 5; i++)
    {
        long us = request(fd, "JOIN_GAME\n", reply, sizeof reply);
        printf("JOIN_GAME (chua dang nhap) %7ld us -> %s", us, reply);
    }

    long us = request(fd, "REGISTER load_000 Load12345\n", reply, sizeof reply);
    printf("REGISTER                   %7ld us -> %s", us, reply);

    for (int i = 0; i < 5; i++)
    {
        us = request(fd, "LOGIN load_000 Load12345\n", reply, sizeof reply);
        printf("LOGIN                      %7ld us -> %s", us, reply);
        if (strncmp(reply, "200", 3) == 0)
            request(fd, "LOGOUT\n", reply, sizeof reply);
    }

    close(fd);
}

typedef struct
{
    int fd;
    char buf[256];
    size_t len;
    int64_t sent_at;
    long rtt_us;
    int ok;
} Bot;

static int read_available(Bot *b)
{
    ssize_t n = recv(b->fd, b->buf + b->len, sizeof b->buf - 1 - b->len, 0);
    if (n <= 0)
        return -1;
    b->len += (size_t)n;
    b->buf[b->len] = '\0';
    return strchr(b->buf, '\n') != NULL;
}

static void login_burst(int n)
{
    static Bot bots[MAX_BOTS];
    char reply[256];
    char line[64];

    for (int i = 0; i < n; i++)
    {
        bots[i].fd = connect_server();
        request(bots[i].fd, "JOIN_GAME\n", reply, sizeof reply);
        bots[i].len = 0;
        bots[i].rtt_us = -1;
        bots[i].ok = 0;
    }

    int64_t burst_start = now_ns();
    for (int i = 0; i < n; i++)
    {
        snprintf(line, sizeof line, "LOGIN load_%03d Load12345\n", i);
        bots[i].sent_at = now_ns();
        send(bots[i].fd, line, strlen(line), 0);
    }

    int done = 0;
    while (done < n)
    {
        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        for (int i = 0; i < n; i++)
        {
            if (bots[i].rtt_us >= 0)
                continue;
            FD_SET(bots[i].fd, &rfds);
            if (bots[i].fd > maxfd)
                maxfd = bots[i].fd;
        }
        if (select(maxfd + 1, &rfds, NULL, NULL, NULL) < 0)
        {
            if (errno == EINTR)
                continue;
            perror("select");
            exit(1);
        }

        int64_t t = now_ns();
        for (int i = 0; i < n; i++)
        {
            if (bots[i].rtt_us >= 0 || !FD_ISSET(bots[i].fd, &rfds))
                continue;
            int r = read_available(&bots[i]);
            if (r == 0)
                continue;
            bots[i].rtt_us = (long)((t - bots[i].sent_at) / 1000);
            bots[i].ok = r == 1 && strncmp(bots[i].buf, "200", 3) == 0;
            done++;
        }
    }
    double total_s = (now_ns() - burst_start) / 1e9;

    long rtts[MAX_BOTS];
    int ok = 0;
    for (int i = 0; i < n; i++)
    {
        rtts[i] = bots[i].rtt_us;
        ok += bots[i].ok;
        close(bots[i].fd);
    }
    qsort(rtts, (size_t)n, sizeof rtts[0], cmp_long);
    printf("n=%3d ok=%3d loi=%d | min=%7.1f p50=%7.1f p95=%7.1f max=%7.1f ms | tong=%.2f s\n",
           n, ok, n - ok, rtts[0] / 1000.0, rtts[n / 2] / 1000.0,
           rtts[(n * 95 + 99) / 100 - 1] / 1000.0, rtts[n - 1] / 1000.0, total_s);
}

typedef struct
{
    int fd;
    int active;
    char buf[8192];
    size_t len;
    char last[1024];
    int64_t mark;
    long wait_us;
} Player;

static Player players[MAX_BOTS];

static int fill(Player *p)
{
    ssize_t n = recv(p->fd, p->buf + p->len, sizeof p->buf - 1 - p->len, 0);
    if (n <= 0)
        return -1;
    p->len += (size_t)n;
    return 0;
}

static int take_line(Player *p, char *out, size_t cap)
{
    char *nl = memchr(p->buf, '\n', p->len);
    if (nl == NULL)
        return 0;
    size_t len = (size_t)(nl - p->buf);
    size_t copy = len < cap - 1 ? len : cap - 1;
    memcpy(out, p->buf, copy);
    out[copy] = '\0';
    p->len -= len + 1;
    memmove(p->buf, nl + 1, p->len);
    return 1;
}

static int is_response(const char *line)
{
    return line[0] >= '1' && line[0] <= '5';
}

static void wait_all(Player *ps, int n, const char *prefix)
{
    size_t plen = prefix != NULL ? strlen(prefix) : 0;
    int pending = 0;
    for (int i = 0; i < n; i++)
    {
        ps[i].wait_us = -1;
        if (ps[i].active)
            pending++;
    }

    while (pending > 0)
    {
        int64_t t = now_ns();
        for (int i = 0; i < n; i++)
        {
            if (!ps[i].active)
                continue;
            while (ps[i].wait_us < 0 && take_line(&ps[i], ps[i].last, sizeof ps[i].last))
            {
                int match = prefix == NULL ? is_response(ps[i].last)
                                           : strncmp(ps[i].last, prefix, plen) == 0;
                if (match)
                {
                    ps[i].wait_us = (long)((t - ps[i].mark) / 1000);
                    pending--;
                }
            }
        }
        if (pending == 0)
            return;

        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        for (int i = 0; i < n; i++)
        {
            if (!ps[i].active || ps[i].wait_us >= 0)
                continue;
            FD_SET(ps[i].fd, &rfds);
            if (ps[i].fd > maxfd)
                maxfd = ps[i].fd;
        }
        struct timeval tv = {35, 0};
        int r = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (r == 0)
        {
            fprintf(stderr, "Qua 35 s van con %d bot chua nhan '%s'\n", pending,
                    prefix != NULL ? prefix : "<phan hoi lenh>");
            exit(1);
        }
        if (r < 0)
        {
            if (errno == EINTR)
                continue;
            perror("select");
            exit(1);
        }
        for (int i = 0; i < n; i++)
        {
            if (ps[i].active && ps[i].wait_us < 0 && FD_ISSET(ps[i].fd, &rfds) && fill(&ps[i]) < 0)
            {
                fprintf(stderr, "bot %d bi server dong ket noi\n", i);
                exit(1);
            }
        }
    }
}

static double print_stats(const char *label, const Player *ps, int n)
{
    long v[MAX_BOTS];
    int m = 0;
    for (int i = 0; i < n; i++)
        if (ps[i].active)
            v[m++] = ps[i].wait_us;
    if (m == 0)
        return 0;
    qsort(v, (size_t)m, sizeof v[0], cmp_long);
    printf("%-9s n=%3d | min=%8.1f p50=%8.1f p95=%8.1f max=%8.1f ms\n", label, m,
           v[0] / 1000.0, v[m / 2] / 1000.0, v[(m * 95 + 99) / 100 - 1] / 1000.0, v[m - 1] / 1000.0);
    return v[m - 1] / 1000.0;
}

static void set_active(Player *ps, int n, int on)
{
    for (int i = 0; i < n; i++)
        ps[i].active = on;
}

static char answer_key[1024];

static void load_answer_key(void)
{
    FILE *f = fopen("questions.txt", "r");
    if (f == NULL)
    {
        perror("questions.txt (hay chay bot tu thu muc goc repo)");
        exit(1);
    }
    char line[2048];
    while (fgets(line, sizeof line, f) != NULL)
    {
        size_t len = strcspn(line, "\r\n");
        line[len] = '\0';
        int id = atoi(line);
        if (id > 0 && id < (int)sizeof answer_key && len > 0)
            answer_key[id] = line[len - 1];
    }
    fclose(f);
}

static char correct_answer(unsigned question_id)
{
    char c = question_id < sizeof answer_key ? answer_key[question_id] : 0;
    if (c < 'A' || c > 'D')
    {
        fprintf(stderr, "Khong biet dap an cua cau %u\n", question_id);
        exit(1);
    }
    return c;
}

static char wrong_answer(char correct)
{
    return correct == 'A' ? 'B' : 'A';
}

static double join_max;
static double question_max;

static int room_open(Player *ps, int n)
{
    char full[32];
    for (int i = 0; i < n; i++)
    {
        memset(&ps[i], 0, sizeof ps[i]);
        ps[i].fd = connect_server();
        ps[i].active = 1;
        login_or_die(ps[i].fd, i);
    }

    snprintf(full, sizeof full, "LOBBY %d ", n);
    for (int i = 0; i < n; i++)
    {
        ps[i].mark = now_ns();
        send(ps[i].fd, "JOIN_GAME\n", 10, 0);
    }
    wait_all(ps, n, full);
    join_max = print_stats("JOIN", ps, n);

    int host = -1;
    for (int i = 0; i < n; i++)
        if (strstr(ps[i].last, "HOST") != NULL)
            host = i;
    if (host < 0)
    {
        fprintf(stderr, "Khong tim thay chu phong\n");
        exit(1);
    }
    return host;
}

static void room_start(Player *ps, int n, int host, unsigned *game_id, unsigned *round_id,
                       unsigned *question_id)
{
    int64_t t0 = now_ns();
    for (int i = 0; i < n; i++)
        ps[i].mark = t0;
    send(ps[host].fd, "START_GAME\n", 11, 0);
    wait_all(ps, n, "QUESTION\t");
    question_max = print_stats("QUESTION", ps, n);
    sscanf(ps[host].last, "QUESTION\t%u\t%u\t%u", game_id, round_id, question_id);
}

static void room_close(Player *ps, int n)
{
    for (int i = 0; i < n; i++)
        close(ps[i].fd);
}

static int answer_burst(Player *ps, int n, const char *label,
                        unsigned game_id, unsigned round_id, char letter, int reverse)
{
    char line[64];
    snprintf(line, sizeof line, "ANSWER %u %u %c\n", game_id, round_id, letter);
    set_active(ps, n, 1);
    for (int k = 0; k < n; k++)
    {
        int i = reverse ? n - 1 - k : k;
        ps[i].mark = now_ns();
        send(ps[i].fd, line, strlen(line), 0);
    }
    wait_all(ps, n, NULL);
    print_stats(label, ps, n);

    int ok = 0;
    int first_ok = -1;
    int others = 0;
    char other_example[64] = "";
    for (int i = 0; i < n; i++)
    {
        if (strncmp(ps[i].last, "200", 3) == 0)
        {
            ok++;
            if (first_ok < 0)
                first_ok = i;
        }
        else
        {
            others++;
            snprintf(other_example, sizeof other_example, "%s", ps[i].last);
        }
    }
    printf("          dap an=%c | nhan 200: %d | ma khac: %d", letter, ok, others);
    if (others > 0)
        printf(" (vd: %s)", other_example);
    printf("\n");
    return first_ok;
}

static void game_start(int n)
{
    Player *ps = players;
    unsigned game_id = 0, round_id = 0, question_id = 0;

    load_answer_key();
    int host = room_open(ps, n);
    room_start(ps, n, host, &game_id, &round_id, &question_id);
    printf("chu phong = bot %d | game=%u round=%u question=%u\n", host, game_id, round_id, question_id);

    answer_burst(ps, n, "ANS_SAI", game_id, round_id, wrong_answer(correct_answer(question_id)), 0);

    for (int i = 0; i < n; i++)
        ps[i].mark = now_ns();
    wait_all(ps, n, "QUESTION\t");
    sscanf(ps[host].last, "QUESTION\t%u\t%u\t%u", &game_id, &round_id, &question_id);

    const char *env = getenv("REVERSE");
    int reverse = env != NULL && strcmp(env, "1") == 0;
    int main_bot = answer_burst(ps, n, reverse ? "ANS_DUNG<" : "ANS_DUNG", game_id, round_id,
                                correct_answer(question_id), reverse);
    printf("nguoi choi chinh = bot %d | round=%u question=%u | gui %s\n", main_bot, round_id,
           question_id, reverse ? "nguoc (bot cuoi gui truoc)" : "xuoi (bot 0 gui truoc)");

    room_close(ps, n);
}

typedef struct
{
    char action;
    const char *status;
    int score;
    int change;
} Expect;

static void send_action(Player *p, unsigned game_id, unsigned round_id, char action)
{
    char line[64];
    if (action == 'S')
        snprintf(line, sizeof line, "SKIP %u %u\n", game_id, round_id);
    else
        snprintf(line, sizeof line, "ANSWER %u %u %c\n", game_id, round_id, action);
    p->mark = now_ns();
    send(p->fd, line, strlen(line), 0);
}

static int play_round(Player *ps, int n, const char *label, unsigned game_id, unsigned round_id,
                      unsigned question_id, const Expect *ex, const int *samples, double *result_max)
{
    char correct = correct_answer(question_id);
    char wrong = wrong_answer(correct);
    int errors = 0;

    for (int i = 0; i < n; i++)
        ps[i].active = ex[i].action != 0;
    for (int i = 0; i < n; i++)
    {
        if (ex[i].action == 0)
            continue;
        char action = ex[i].action == 'C' ? correct : ex[i].action == 'W' ? wrong : 'S';
        send_action(&ps[i], game_id, round_id, action);
    }
    int64_t sent_done = now_ns();
    wait_all(ps, n, NULL);
    for (int i = 0; i < n; i++)
    {
        if (ps[i].active && strncmp(ps[i].last, "200", 3) != 0)
        {
            if (errors < 3)
                printf("  SAI bot %d: phan hoi '%s'\n", i, ps[i].last);
            errors++;
        }
    }

    for (int i = 0; i < n; i++)
    {
        ps[i].active = 1;
        ps[i].mark = sent_done;
    }
    wait_all(ps, n, "ROUND_RESULT ");
    *result_max = print_stats(label, ps, n);

    int matched = 0;
    for (int i = 0; i < n; i++)
    {
        char letter;
        char status[16];
        int score;
        int change;
        int ok = sscanf(ps[i].last, "ROUND_RESULT %c %15s %d %d", &letter, status, &score, &change) == 4 &&
                 letter == correct && strcmp(status, ex[i].status) == 0 &&
                 score == ex[i].score && change == ex[i].change;
        if (ok)
            matched++;
        else
        {
            if (errors < 3)
                printf("  SAI bot %d: '%s' | mong doi %c %s %d %d\n", i, ps[i].last, correct,
                       ex[i].status, ex[i].score, ex[i].change);
            errors++;
        }
    }
    printf("          cau %u dap an %c | %d/%d dong ROUND_RESULT dung ky vong\n",
           question_id, correct, matched, n);
    for (int s = 0; s < 4; s++)
        printf("          bot %2d: %s\n", samples[s], ps[samples[s]].last);
    return errors;
}

static void next_round(Player *ps, int n, const Expect *ex, int main_bot,
                       unsigned *game_id, unsigned *round_id, unsigned *question_id)
{
    for (int i = 0; i < n; i++)
        ps[i].active = strcmp(ex[i].status, "MAIN") == 0 || strcmp(ex[i].status, "CORRECT") == 0 ||
                       strcmp(ex[i].status, "SKIPPED") == 0;
    wait_all(ps, n, "ROUND_QUESTION\t");
    sscanf(ps[main_bot].last, "ROUND_QUESTION\t%u\t%u\t%u", game_id, round_id, question_id);
}

static void set_expect(Expect *e, char action, const char *status, int score, int change)
{
    e->action = action;
    e->status = status;
    e->score = score;
    e->change = change;
}

static int round_scenario(void)
{
    const int n = 100;
    Player *ps = players;
    static Expect ex[MAX_BOTS];
    unsigned game_id = 0, round_id = 0, question_id = 0;
    double rmax[4] = {0};
    int errors = 0;

    load_answer_key();
    int host = room_open(ps, n);
    room_start(ps, n, host, &game_id, &round_id, &question_id);

    set_active(ps, n, 0);
    ps[0].active = 1;
    send_action(&ps[0], game_id, round_id, correct_answer(question_id));
    wait_all(ps, n, NULL);
    set_active(ps, n, 1);
    wait_all(ps, n, "ROUND_QUESTION\t");
    sscanf(ps[0].last, "ROUND_QUESTION\t%u\t%u\t%u", &game_id, &round_id, &question_id);
    printf("Vong chon: bot 0 tra loi dung -> nguoi choi chinh | game=%u round=%u\n", game_id, round_id);

    for (int i = 0; i < n; i++)
    {
        if (i == 0)
            set_expect(&ex[i], 'C', "MAIN", 51000, 50000);
        else if (i < 50)
            set_expect(&ex[i], 'C', "CORRECT", 1000, 0);
        else
            set_expect(&ex[i], 'W', "WRONG", 0, -1000);
    }
    errors += play_round(ps, n, "R1_DUNG", game_id, round_id, question_id, ex, (int[]){0, 1, 49, 50}, &rmax[0]);
    next_round(ps, n, ex, 0, &game_id, &round_id, &question_id);

    for (int i = 0; i < n; i++)
    {
        if (i == 0)
            set_expect(&ex[i], 'W', "WRONG", 0, -51000);
        else if (i <= 5)
            set_expect(&ex[i], 'C', "CORRECT", 8286, 7286);
        else if (i <= 7)
            set_expect(&ex[i], 'C', "CORRECT", 8285, 7285);
        else if (i < 50)
            set_expect(&ex[i], 'W', "WRONG", 0, -1000);
        else
            set_expect(&ex[i], 0, "SPECTATOR", 0, 0);
    }
    errors += play_round(ps, n, "R2_SAI", game_id, round_id, question_id, ex, (int[]){0, 1, 6, 8}, &rmax[1]);
    next_round(ps, n, ex, 1, &game_id, &round_id, &question_id);

    for (int i = 0; i < n; i++)
    {
        if (i == 1)
            set_expect(&ex[i], 'S', "SKIPPED", 4143, -4143);
        else if (i == 2)
            set_expect(&ex[i], 'C', "CORRECT", 17953, 9667);
        else if (i == 3 || i == 4)
            set_expect(&ex[i], 'C', "CORRECT", 17952, 9666);
        else if (i == 5)
            set_expect(&ex[i], 'W', "WRONG", 0, -8286);
        else if (i == 6 || i == 7)
            set_expect(&ex[i], 'W', "WRONG", 0, -8285);
        else
            set_expect(&ex[i], 0, "SPECTATOR", 0, 0);
    }
    errors += play_round(ps, n, "R3_BOQUA", game_id, round_id, question_id, ex, (int[]){1, 2, 3, 5}, &rmax[2]);
    next_round(ps, n, ex, 1, &game_id, &round_id, &question_id);

    for (int i = 0; i < n; i++)
    {
        if (i == 1)
            set_expect(&ex[i], 'C', "MAIN", 58000, 53857);
        else if (i == 2)
            set_expect(&ex[i], 'W', "WRONG", 0, -17953);
        else if (i == 3 || i == 4)
            set_expect(&ex[i], 'W', "WRONG", 0, -17952);
        else
            set_expect(&ex[i], 0, "SPECTATOR", 0, 0);
    }
    errors += play_round(ps, n, "R4_THANG", game_id, round_id, question_id, ex, (int[]){1, 2, 0, 99}, &rmax[3]);

    set_active(ps, n, 1);
    wait_all(ps, n, "GAME_WON");
    int won = 0;
    for (int i = 0; i < n; i++)
        won += strcmp(ps[i].last, "GAME_WON load_001 58000") == 0;
    printf("GAME_WON  %d/%d bot nhan 'GAME_WON load_001 58000'\n", won, n);
    errors += n - won;

    room_close(ps, n);
    printf("SUMMARY game=%u loi=%d join_max=%.1f question_max=%.1f r1=%.1f r2=%.1f r3=%.1f r4=%.1f\n",
           game_id, errors, join_max, question_max, rmax[0], rmax[1], rmax[2], rmax[3]);
    printf("KET QUA: %s\n", errors == 0 ? "DAT" : "KHONG DAT");
    return errors == 0 ? 0 : 1;
}

static int probe(int fd)
{
    if (send(fd, "JOIN_GAME\n", 10, 0) < 0)
        return 0;
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv = {2, 0};
    if (select(fd + 1, &rfds, NULL, NULL, &tv) <= 0)
        return 0;
    char buf[256];
    ssize_t k = recv(fd, buf, sizeof buf - 1, 0);
    return k > 0 && buf[0] >= '1' && buf[0] <= '5';
}

static void capacity(int n)
{
    static int fds[MAX_BOTS];
    int served = 0;
    int rejected = 0;
    int first_rejected = -1;

    for (int i = 0; i < n; i++)
    {
        fds[i] = connect_server();
        if (probe(fds[i]))
            served++;
        else
        {
            rejected++;
            if (first_rejected < 0)
                first_rejected = i + 1;
            close(fds[i]);
            fds[i] = -1;
        }
    }
    int still = fds[0] >= 0 && probe(fds[0]);
    printf("CAPACITY n=%3d | phuc vu=%3d | tu choi=%3d (dau tien: ket noi thu %d) | ket noi cu van chay: %s\n",
           n, served, rejected, first_rejected, still ? "CO" : "KHONG");

    for (int i = 0; i < n; i++)
        if (fds[i] >= 0)
            close(fds[i]);
    usleep(300000);
    int fd = connect_server();
    printf("          phuc hoi sau khi dong het: %s\n", probe(fd) ? "DAT" : "KHONG DAT");
    close(fd);
}

static void slow_client(int pairs)
{
    int slow = open_socket(1024);
    login_or_die(slow, 98);
    send(slow, "JOIN_GAME\n", 10, 0);

    Player *churn = &players[0];
    memset(churn, 0, sizeof *churn);
    churn->fd = connect_server();
    churn->active = 1;
    login_or_die(churn->fd, 99);

    long *rtt = malloc(sizeof(long) * (size_t)pairs * 2);
    int m = 0;
    const char *cmds[2] = {"JOIN_GAME\n", "LEAVE_GAME\n"};
    for (int k = 0; k < pairs; k++)
    {
        for (int c = 0; c < 2; c++)
        {
            churn->mark = now_ns();
            send(churn->fd, cmds[c], strlen(cmds[c]), 0);
            wait_all(churn, 1, NULL);
            if (strncmp(churn->last, "200", 3) != 0)
            {
                printf("  client khoe nhan loi: %s\n", churn->last);
                exit(1);
            }
            rtt[m++] = churn->wait_us;
        }
    }
    qsort(rtt, (size_t)m, sizeof rtt[0], cmp_long);
    printf("SLOW      client khoe: %d lenh | p50=%.3f p99=%.3f max=%.3f ms | loi=0\n", m,
           rtt[m / 2] / 1000.0, rtt[(m * 99 + 99) / 100 - 1] / 1000.0, rtt[m - 1] / 1000.0);
    free(rtt);

    long bytes = 0;
    int closed = 0;
    char buf[65536];
    while (1)
    {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(slow, &rfds);
        struct timeval tv = {2, 0};
        if (select(slow + 1, &rfds, NULL, NULL, &tv) <= 0)
            break;
        ssize_t k = recv(slow, buf, sizeof buf, 0);
        if (k <= 0)
        {
            closed = 1;
            break;
        }
        bytes += k;
    }
    printf("          client khong doc: server %s ket noi (client doc duoc %ld byte truoc do)\n",
           closed ? "DA DONG" : "CHUA DONG", bytes);
    close(slow);
    close(churn->fd);
}

static void partial_line(void)
{
    char reply[256];
    const char *head = "LOGIN load_097 Load12";
    int half = connect_server();
    send(half, head, strlen(head), 0);

    int fd = connect_server();
    long v[20];
    for (int k = 0; k < 20; k++)
        v[k] = request(fd, "JOIN_GAME\n", reply, sizeof reply);
    qsort(v, 20, sizeof v[0], cmp_long);
    printf("PARTIAL   client khoe khi co dong do dang: p50=%.3f max=%.3f ms\n", v[10] / 1000.0, v[19] / 1000.0);

    request(half, "345\n", reply, sizeof reply);
    printf("          dong LOGIN gui lam 2 lan -> %s", reply);

    int big = connect_server();
    char junk[1100];
    memset(junk, 'x', sizeof junk);
    send(big, junk, sizeof junk, 0);
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(big, &rfds);
    struct timeval tv = {2, 0};
    int closed = 0;
    if (select(big + 1, &rfds, NULL, NULL, &tv) > 0)
        closed = recv(big, reply, sizeof reply, 0) <= 0;
    printf("          dong dai 1100 byte khong co \\n -> server %s ket noi\n", closed ? "DA DONG" : "CHUA DONG");

    close(big);
    close(fd);
    close(half);
}

static int parse_n(const char *text, int min)
{
    int n = atoi(text);
    if (n < min || n > MAX_BOTS)
    {
        fprintf(stderr, "n phai trong %d..%d\n", min, MAX_BOTS);
        exit(1);
    }
    return n;
}

int main(int argc, char *argv[])
{
    signal(SIGPIPE, SIG_IGN);
    if (argc == 3 && strcmp(argv[1], "setup") == 0)
        setup_accounts(atoi(argv[2]));
    else if (argc == 3 && strcmp(argv[1], "login") == 0)
        login_burst(parse_n(argv[2], 1));
    else if (argc == 3 && strcmp(argv[1], "game") == 0)
        game_start(parse_n(argv[2], 2));
    else if (argc == 2 && strcmp(argv[1], "round") == 0)
        return round_scenario();
    else if (argc == 3 && strcmp(argv[1], "capacity") == 0)
        capacity(parse_n(argv[2], 1));
    else if (argc == 2 && strcmp(argv[1], "slow") == 0)
        slow_client(20000);
    else if (argc == 2 && strcmp(argv[1], "partial") == 0)
        partial_line();
    else
        run_baseline();
    return 0;
}
