/* hai_chat - the FSM chat as a command. The engine is hai_chat_core (shared with hai and the window).
 * Usage: hai_chat calib <datadir> <ledger>
 *        hai_chat turn  <datadir> <ledger> <input...>
 *        hai_chat grade <datadir> <ledger> <0-4>
 *        hai_chat state <ledger>
 *        hai_chat stats <datadir> <ledger>
 * Exit (turn): 0 reply, 1 chat done, 2 setup missing, 3 ledger write failed.
 * Exit (grade): 0 ok, 2 setup, 3 write failed, 4 bad grade, 5 no reply yet, 6 daily cap, 7 already graded.
 * Exit (usage): 8. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include "hai_chat_core.h"

/* The TOOL RUNNER (2026-12-14, book/30): the ONLY place hai starts a process. It runs ops/hai_tool (fork + exec, no shell) with the config of <datadir>/tools.pdl:
 *   ROOT | <absolute sandbox folder>      BIN | <absolute path of the compiled hai_tool>      PERMS | <permissions file> (default <datadir>/tool_perms.pdl)
 * No ROOT or no BIN or a BIN that is not executable = tools are off (-1). The tool gets 10 seconds and its output is cut at the caller's size. The config is an INPUT, never written by hai. */
static int tl_conf(const char *datadir, const char *key, char *dst, size_t cap) {
    char path[1100], line[1200]; if (snprintf(path, sizeof path, "%s/tools.pdl", datadir) >= (int)sizeof path) return 0;
    FILE *f = fopen(path, "r"); if (!f) return 0; int found = 0; size_t kl = strlen(key);
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, key, kl) != 0) continue;
        const char *p = line + kl; while (*p == ' ' || *p == '\t') p++; if (*p != '|') continue; p++; while (*p == ' ' || *p == '\t') p++;
        size_t n = strlen(p); while (n > 0 && (p[n - 1] == '\n' || p[n - 1] == '\r' || p[n - 1] == ' ')) n--;
        if (n > 0 && n < cap) { memcpy(dst, p, n); dst[n] = 0; found = 1; break; }
    }
    fclose(f); return found;
}
static int tool_runner(const char *datadir, const char *verb, const char *const *args, int nargs, char *out, size_t cap) {
    char root[1024], bin[1024], perms[1100];
    if (!tl_conf(datadir, "ROOT", root, sizeof root) || !tl_conf(datadir, "BIN", bin, sizeof bin)) return -1;
    if (access(bin, X_OK) != 0) return -1;
    if (!tl_conf(datadir, "PERMS", perms, sizeof perms) && snprintf(perms, sizeof perms, "%s/tool_perms.pdl", datadir) >= (int)sizeof perms) return -1;
    if (strcmp(verb, "status") == 0) { snprintf(out, cap, "tools on"); return 0; }
    if (nargs < 0 || nargs > 3) return 4;
    const char *av[10]; int ac = 0; av[ac++] = bin; av[ac++] = perms; av[ac++] = root; av[ac++] = verb;
    for (int i = 0; i < nargs; i++) av[ac++] = args[i];
    av[ac] = NULL;
    int pfd[2]; if (pipe(pfd) != 0) return 4;
    pid_t pid = fork(); if (pid < 0) { close(pfd[0]); close(pfd[1]); return 4; }
    if (pid == 0) {
        dup2(pfd[1], 1); close(pfd[0]); close(pfd[1]);
        int dn = open("/dev/null", O_WRONLY); if (dn >= 0) { dup2(dn, 2); close(dn); }
        execv(bin, (char *const *)av); _exit(127);
    }
    close(pfd[1]);
    size_t got = 0; out[0] = 0; time_t t0 = time(NULL); int timed_out = 0, cut = 0;
    for (;;) {
        struct pollfd pl = { pfd[0], POLLIN, 0 };
        if (time(NULL) - t0 >= 10) { timed_out = 1; break; }
        int pr = poll(&pl, 1, 500); if (pr < 0) break; if (pr == 0) continue;
        char tmp[2048]; ssize_t n = read(pfd[0], tmp, sizeof tmp); if (n <= 0) break;
        size_t room = cap - 1 - got; size_t take = (size_t)n < room ? (size_t)n : room;
        if (take < (size_t)n) cut = 1;                      /* more came than fits: keep draining so the tool can finish, and say so below */
        memcpy(out + got, tmp, take); got += take; out[got] = 0;
    }
    close(pfd[0]);
    if (timed_out) kill(pid, SIGKILL);
    int st = 0; waitpid(pid, &st, 0);
    if (timed_out) { snprintf(out, cap, "ERROR the tool took longer than 10 seconds and was stopped"); return 4; }
    if (cut && cap > 100) {
        char note[80]; int nn = snprintf(note, sizeof note, "\n[output cut here at %zu bytes]", cap - 1);
        if (nn > 0 && (size_t)nn < sizeof note) memcpy(out + (cap - 1 - (size_t)nn), note, (size_t)nn + 1);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : 4;
}

int main(int argc, char **argv) {
    hai_chat_set_tool_runner(tool_runner);
    char out[8192];   /* a tool result can be long (read shows up to 32 KiB; the engine says so when it cuts) */
    if (argc >= 4 && strcmp(argv[1], "turn") == 0) {
        char input[1024] = "";
        for (int i = 4; i < argc; i++) {
            if (i > 4) strncat(input, " ", sizeof input - strlen(input) - 1);
            strncat(input, argv[i], sizeof input - strlen(input) - 1);
        }
        int rc = hai_chat_turn(argv[2], argv[3], input, out, sizeof out);
        printf("%s\n", out);
        return rc;
    }
    if (argc == 5 && strcmp(argv[1], "grade") == 0) {
        char *end = NULL;
        long g = strtol(argv[4], &end, 10);
        if (!end || *end != 0 || argv[4][0] == 0) { printf("grade must be 0 to 4\n"); return 4; }
        int rc = hai_chat_grade(argv[2], argv[3], (int)g, (long)time(NULL), out, sizeof out);
        printf("%s\n", out);
        return rc;
    }
    if (argc == 3 && strcmp(argv[1], "state") == 0) {
        hai_chat_state(argv[2], out, sizeof out);
        printf("%s\n", out);
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "bank") == 0) {             /* hai_chat bank <datadir> <ledger>: everything this agent knows, one line per item */
        static char out[65536];
        int rc = hai_chat_bank(argv[2], argv[3], out, sizeof out);
        fputs(out, stdout); if (rc) putchar('\n');
        return rc;
    }
    if (argc == 4 && strcmp(argv[1], "viz") == 0) {             /* hai_chat viz <datadir> <ledger>: the dashboard data, one line per point */
        static char vout[65536];
        int rc = hai_chat_viz(argv[2], argv[3], vout, sizeof vout);
        fputs(vout, stdout); if (rc) putchar('\n');
        return rc;
    }
    if (argc == 5 && strcmp(argv[1], "detail") == 0) {          /* hai_chat detail <datadir> <ledger> <concept:id|taught:word>: one item, for the dashboard drill-down */
        static char dout[65536];
        int rc = hai_chat_detail(argv[2], argv[3], argv[4], dout, sizeof dout);
        fputs(dout, stdout); if (rc) putchar('\n');
        return rc;
    }
    if (argc >= 3 && strcmp(argv[1], "why") == 0) {              /* hai_chat why <ledger> [turn number | last]: how that reply was decided */
        FILE *lf = fopen(argv[2], "r"); if (!lf) { printf("no ledger\n"); return 2; }
        int want = (argc > 3 && strcmp(argv[3], "last") != 0) ? atoi(argv[3]) : -1, turn = 0, found = 0; char line[2048], inp[512] = "", w[1200] = "";
        while (fgets(line, sizeof line, lf)) {
            line[strcspn(line, "\r\n")] = 0;
            if (strncmp(line, "TURN|", 5) == 0) { turn++; char *p = strchr(line + 5, '|'); if (p) { char *e = strchr(p + 1, '|'); if (e) *e = 0; snprintf(inp, sizeof inp, "%s", p + 1); } }
            else if (strncmp(line, "WHY|", 4) == 0 && (want < 0 || turn == want)) { char *p = strchr(line + 4, '|'); if (p) p = strchr(p + 1, '|'); snprintf(w, sizeof w, "%s", p ? p + 1 : ""); found = 1; if (want >= 0) break; }
        }
        fclose(lf);
        if (!found) { printf("no WHY row (older ledger, or no such turn)\n"); return 1; }
        printf("you said: %s\nwhy: %s\n", inp, w);
        return 0;
    }
    if (argc >= 6 && strcmp(argv[1], "cmd") == 0) {              /* hai_chat cmd <datadir> <ledger> <lever> <arg1> [arg2] */
        char out[512];
        int rc = hai_chat_cmd(argv[2], argv[3], argv[4], argv[5], argc > 6 ? argv[6] : "", (long)time(NULL), out, sizeof out);
        printf("%s\n", out);
        return rc;
    }
    if (argc >= 5 && strcmp(argv[1], "mark") == 0) {            /* hai_chat mark <datadir> <ledger> <word> [high|normal] */
        char out[256];
        int rc = hai_chat_mark(argv[2], argv[3], argv[4], argc > 5 ? argv[5] : "high", (long)time(NULL), out, sizeof out);
        printf("%s\n", out);
        return rc;
    }
    if (argc == 4 && strcmp(argv[1], "stats") == 0) {
        int rc = hai_chat_stats(argv[2], argv[3], out, sizeof out);
        printf("%s", out);
        return rc;
    }
    if (argc == 4 && strcmp(argv[1], "calib") == 0) {
        int rc = hai_chat_calibration(argv[2], argv[3], out, sizeof out);
        printf("%s", out);
        return rc;
    }
    fprintf(stderr, "usage: hai_chat turn <datadir> <ledger> <input...> | grade <datadir> <ledger> <0-4> | state <ledger> | stats <datadir> <ledger>\n");
    return 8;
}
