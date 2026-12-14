/* hai_tool - the sandboxed file tools of hai (2026-12-14; design: book/25 section 5, book/30).
 *
 *   hai_tool <perms.pdl> <root> read    <path>
 *   hai_tool <perms.pdl> <root> ls      [<path>]
 *   hai_tool <perms.pdl> <root> grep    <pattern> [<path>]     fixed text, case sensitive, recursive, never follows a symlink
 *   hai_tool <perms.pdl> <root> write   <path> <text>          creates a NEW file only
 *   hai_tool <perms.pdl> <root> replace <path> <text>          the old file is first copied to <path>.hai-bak
 *   hai_tool <perms.pdl> <root> check   <write|replace> <path> <text>   the same checks as the verb, changes nothing
 *
 * This is the ONE place where the path and permission rules live. The chat engine only calls it (fork/exec, no shell); an agent of any kind can use it the same way.
 * Output goes to stdout. Exit: 0 ok, 2 usage, 3 REFUSED (stdout: "REFUSED <reason>"), 4 an I/O error (stdout: "ERROR <what>").
 *
 * Rules (each has a case in cases/hai_tool.pdl):
 *  - perms.pdl rows:  ALLOW | verb     DENY | verb (wins)     DENYNAME | text (a path containing it is refused)     CAP | name | number (never above the built-in limit)
 *    A verb with no ALLOW row is refused. Nothing a chat says can change this file (the agent never grants itself a permission).
 *  - The path is relative to the sandbox root. Absolute paths, "..", a backslash and an empty name are refused. The root is resolved with realpath;
 *    the target is resolved with realpath (for a new file: its parent); the result must be the root or below it, so a symlink that leaves the root is refused.
 *    The deny names are checked on the path as typed AND on the resolved path, so a link inside the root to a denied name is refused too.
 *  - The root must exist, be a directory, be at least two levels deep, and must not itself contain a deny name (xyzfs/users is one).
 *  - Caps (defaults, overridable downwards by CAP rows): read 32768 bytes, write 16384 bytes, grep 100 matches / 3000 files / 1048576 bytes per file / depth 8, ls 200 entries.
 *  - Text only: a file with a NUL byte near the start is refused by read and skipped by grep. A symlink is never followed by grep and never listed as a file.
 *  - Known limit: between the check and the open another process could swap a path (a race); the open uses O_NOFOLLOW on the resolved path to narrow it.
 * Footprint: runs once per call and exits; no daemon, no file besides the ones it is asked to write (and <path>.hai-bak for replace). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdarg.h>

#define PL 4096
#define MAXDENY 64
#define HARD_READ 262144
#define HARD_WRITE 65536
#define HARD_MATCHES 1000
#define HARD_FILES 20000
#define HARD_FILEBYTES 8388608
#define HARD_LS 2000

static char g_deny[MAXDENY][128]; static int g_ndeny = 0;
static char g_allow[16][16]; static int g_nallow = 0;
static char g_denyverb[16][16]; static int g_ndenyverb = 0;
static long cap_read = 32768, cap_write = 16384, cap_matches = 100, cap_files = 3000, cap_filebytes = 1048576, cap_ls = 200;
static char g_root[PL];

/* a path that would not fit is REFUSED, never silently cut (a cut path could name another file) */
static int pf(char *dst, size_t n, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int r = vsnprintf(dst, n, fmt, ap); va_end(ap);
    if (r < 0 || (size_t)r >= n) { if (n) dst[0] = 0; return 1; }
    return 0;
}
static int refuse(const char *why) { printf("REFUSED %s\n", why); return 3; }
static int ioerr(const char *what) { printf("ERROR %s: %s\n", what, strerror(errno)); return 4; }

static char *trim(char *s) { while (*s == ' ' || *s == '\t') s++; char *e = s + strlen(s); while (e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0; return s; }

static void default_deny(void) {
    static const char *const d[] = { "xyzfs/users", ".env", "wallet", "passphrase", "id_rsa", "id_ed25519", ".pem", ".key", "secret", "credential", "providers.json", ".ssh", "api_key", "apikey", ".git/", "password", ".netrc", ".npmrc", ".pypirc", "private_key", NULL };
    for (int i = 0; d[i] && g_ndeny < MAXDENY; i++) snprintf(g_deny[g_ndeny++], sizeof g_deny[0], "%s", d[i]);
}
static int load_perms(const char *path) {
    default_deny();                                          /* the built-in deny names always apply; DENYNAME rows only add */
    FILE *f = fopen(path, "r"); if (!f) return 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *t = trim(line); if (!*t || *t == '#') continue;
        char *f1 = strtok(t, "|"), *f2 = strtok(NULL, "|"), *f3 = strtok(NULL, "|");
        if (!f1 || !f2) continue;
        f1 = trim(f1); f2 = trim(f2);
        if (!strcmp(f1, "ALLOW") && g_nallow < 16) snprintf(g_allow[g_nallow++], 16, "%.15s", f2);
        else if (!strcmp(f1, "DENY") && g_ndenyverb < 16) snprintf(g_denyverb[g_ndenyverb++], 16, "%.15s", f2);
        else if (!strcmp(f1, "DENYNAME") && g_ndeny < MAXDENY && *f2) snprintf(g_deny[g_ndeny++], sizeof g_deny[0], "%.127s", f2);
        else if (!strcmp(f1, "CAP") && f3) {
            long v = atol(trim(f3)); if (v < 1) continue;
            if (!strcmp(f2, "read_bytes")) cap_read = v < HARD_READ ? v : HARD_READ;
            else if (!strcmp(f2, "write_bytes")) cap_write = v < HARD_WRITE ? v : HARD_WRITE;
            else if (!strcmp(f2, "grep_matches")) cap_matches = v < HARD_MATCHES ? v : HARD_MATCHES;
            else if (!strcmp(f2, "grep_files")) cap_files = v < HARD_FILES ? v : HARD_FILES;
            else if (!strcmp(f2, "grep_file_bytes")) cap_filebytes = v < HARD_FILEBYTES ? v : HARD_FILEBYTES;
            else if (!strcmp(f2, "ls_entries")) cap_ls = v < HARD_LS ? v : HARD_LS;
        }
    }
    fclose(f); return 1;
}
static int allowed(const char *verb) {
    for (int i = 0; i < g_ndenyverb; i++) if (!strcmp(g_denyverb[i], verb)) return 0;
    for (int i = 0; i < g_nallow; i++) if (!strcmp(g_allow[i], verb)) return 1;
    return 0;
}
static int has_denied(const char *s) {                       /* case-insensitive substring test against every deny name */
    char low[PL]; size_t n = strlen(s); if (n >= sizeof low - 1) n = sizeof low - 2;
    for (size_t i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)s[i]);
    low[n++] = '/'; low[n] = 0;         /* a trailing slash is appended so a bare ".git" folder name matches the ".git/" deny name */

    for (int i = 0; i < g_ndeny; i++) {
        char d[128]; size_t m = strlen(g_deny[i]); for (size_t k = 0; k <= m; k++) d[k] = (char)tolower((unsigned char)g_deny[i][k]);
        if (strstr(low, d)) return 1;
    }
    return 0;
}
static int under_root(const char *real) {
    size_t rl = strlen(g_root);
    return strncmp(real, g_root, rl) == 0 && (real[rl] == 0 || real[rl] == '/');
}
static const char *rel_of(const char *real) { size_t rl = strlen(g_root); return real[rl] == '/' ? real + rl + 1 : "."; }

/* Validate the typed relative path text; 0 ok, else a reason. */
static const char *check_typed(const char *p) {
    if (!*p) return NULL;
    if (p[0] == '/') return "absolute paths are not allowed";
    if (strchr(p, '\\')) return "a backslash is not allowed in a path";
    if (strlen(p) >= PL - 2 - strlen(g_root)) return "the path is too long";
    const char *s = p;
    while (*s) {                                             /* every component: no ".." */
        const char *e = strchr(s, '/'); size_t n = e ? (size_t)(e - s) : strlen(s);
        if (n == 2 && s[0] == '.' && s[1] == '.') return "\"..\" is not allowed in a path";
        if (!e) break;
        s = e + 1;
    }
    if (has_denied(p)) return "that name is on the deny list (private data)";
    return NULL;
}
/* Resolve an EXISTING path inside the root into out (an absolute real path). Returns NULL or a reason; *missing is set when it does not exist. */
static const char *resolve_existing(const char *p, char *out, int *missing) {
    char full[PL]; *missing = 0;
    const char *why = check_typed(p); if (why) return why;
    if (pf(full, sizeof full, "%s/%s", g_root, *p ? p : ".")) return "the path is too long";
    char *rp = realpath(full, out);
    if (!rp) { if (errno == ENOENT || errno == ENOTDIR) { *missing = 1; return "no such file or directory"; } return "cannot resolve the path"; }
    if (!under_root(out)) return "the path leaves the sandbox (a symlink or a relative escape)";
    if (has_denied(rel_of(out))) return "that name is on the deny list (private data)";
    return NULL;
}
/* Resolve a path that may not exist yet: its parent must exist inside the root. Out = absolute path of the (possibly new) target. */
static const char *resolve_new(const char *p, char *out, int *exists) {
    *exists = 0;
    const char *why = check_typed(p); if (why) return why;
    if (!*p) return "a file name is needed";
    char full[PL], tmp[PL];
    if (pf(full, sizeof full, "%s/%s", g_root, p)) return "the path is too long";
    char *rp = realpath(full, tmp);
    if (rp) { if (!under_root(tmp)) return "the path leaves the sandbox (a symlink or a relative escape)"; if (has_denied(rel_of(tmp))) return "that name is on the deny list (private data)"; snprintf(out, PL, "%s", tmp); *exists = 1; return NULL; }
    if (errno != ENOENT) return "cannot resolve the path";
    char dir[PL], base[PL];
    if (pf(dir, sizeof dir, "%s", full)) return "the path is too long";
    char *sl = strrchr(dir, '/'); if (!sl) return "bad path";
    if (pf(base, sizeof base, "%s", sl + 1)) return "the path is too long";
    *sl = 0;
    if (!*base || !strcmp(base, ".") || !strcmp(base, "..")) return "a file name is needed";
    char rdir[PL]; if (!realpath(dir, rdir)) return "the folder does not exist";
    if (!under_root(rdir)) return "the path leaves the sandbox (a symlink or a relative escape)";
    if (pf(out, PL, "%s/%s", rdir, base)) return "the path is too long";
    if (has_denied(rel_of(out))) return "that name is on the deny list (private data)";
    return NULL;
}
static int looks_binary(const unsigned char *b, size_t n) { size_t m = n < 512 ? n : 512; for (size_t i = 0; i < m; i++) if (b[i] == 0) return 1; return 0; }

static int do_read(const char *p) {
    char real[PL]; int missing; const char *why = resolve_existing(p, real, &missing);
    if (why) return refuse(why);
    struct stat st; if (stat(real, &st) != 0) return ioerr("stat");
    if (!S_ISREG(st.st_mode)) return refuse("not a regular file (use ls for a folder)");
    int fd = open(real, O_RDONLY | O_NOFOLLOW); if (fd < 0) return ioerr("open");
    char *buf = malloc((size_t)cap_read + 1); if (!buf) { close(fd); return ioerr("memory"); }
    ssize_t n = read(fd, buf, (size_t)cap_read); close(fd);
    if (n < 0) { free(buf); return ioerr("read"); }
    if (looks_binary((unsigned char *)buf, (size_t)n)) { free(buf); return refuse("binary file (text only)"); }
    fwrite(buf, 1, (size_t)n, stdout);
    if (n > 0 && buf[n - 1] != '\n') putchar('\n');
    if ((long long)st.st_size > n) printf("[truncated: showed %ld of %lld bytes]\n", (long)n, (long long)st.st_size);
    free(buf); return 0;
}
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static int do_ls(const char *p) {
    char real[PL]; int missing; const char *why = resolve_existing(p, real, &missing);
    if (why) return refuse(why);
    struct stat st; if (stat(real, &st) != 0 || !S_ISDIR(st.st_mode)) return refuse("not a folder (use read for a file)");
    DIR *d = opendir(real); if (!d) return ioerr("opendir");
    char **names = calloc((size_t)cap_ls + 1, sizeof *names); int n = 0, hidden = 0, total = 0; struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        total++;
        char child[PL];
        if (pf(child, sizeof child, "%s/%s", real, e->d_name)) continue;
        if (has_denied(rel_of(child))) { hidden++; continue; }
        struct stat ls; if (lstat(child, &ls) != 0) continue;
        char tag = S_ISDIR(ls.st_mode) ? '/' : S_ISLNK(ls.st_mode) ? '@' : 0;
        if (n < cap_ls) {
            char *nm = malloc(strlen(e->d_name) + 2); sprintf(nm, "%s%c", e->d_name, tag ? tag : 0); names[n++] = nm; }
    }
    closedir(d); qsort(names, (size_t)n, sizeof *names, cmp_str);
    for (int i = 0; i < n; i++) { puts(names[i]); free(names[i]); }
    free(names);
    if (total - hidden > n) printf("[showing %d of %d entries]\n", n, total - hidden);
    if (hidden) printf("[%d entries hidden: private names]\n", hidden);
    if (n == 0 && !hidden) puts("(empty)");
    return 0;
}
typedef struct { const char *pat; long matches, files; int hit_cap; } gstate_t;
static void grep_file(const char *real, gstate_t *g) {
    struct stat st; if (lstat(real, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > cap_filebytes) return;
    int fd = open(real, O_RDONLY | O_NOFOLLOW); if (fd < 0) return;
    char *buf = malloc((size_t)st.st_size + 1); if (!buf) { close(fd); return; }
    ssize_t n = read(fd, buf, (size_t)st.st_size); close(fd);
    if (n <= 0 || looks_binary((unsigned char *)buf, (size_t)n)) { free(buf); return; }
    buf[n] = 0; g->files++;
    long ln = 1; char *s = buf;
    while (s && *s) {
        char *nl = strchr(s, '\n'); if (nl) *nl = 0;
        if (strstr(s, g->pat)) {
            if (g->matches >= cap_matches) { g->hit_cap = 1; break; }
            printf("%s:%ld:%.160s\n", rel_of(real), ln, s); g->matches++;
        }
        if (!nl) break;
        s = nl + 1;
        ln++;
    }
    free(buf);
}
static void grep_walk(const char *dir, int depth, gstate_t *g) {
    if (depth > 8 || g->hit_cap || g->files >= cap_files) return;
    DIR *d = opendir(dir); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && !g->hit_cap && g->files < cap_files) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !strcmp(e->d_name, ".git")) continue;
        char child[PL];
        if (pf(child, sizeof child, "%s/%s", dir, e->d_name)) continue;
        if (has_denied(rel_of(child))) continue;
        struct stat st; if (lstat(child, &st) != 0 || S_ISLNK(st.st_mode)) continue;   /* a symlink is never followed */
        if (S_ISDIR(st.st_mode)) grep_walk(child, depth + 1, g); else if (S_ISREG(st.st_mode)) grep_file(child, g);
    }
    closedir(d);
}
static int do_grep(const char *pat, const char *p) {
    if (!*pat) return refuse("an empty search text");
    char real[PL]; int missing; const char *why = resolve_existing(p, real, &missing);
    if (why) return refuse(why);
    struct stat st; if (stat(real, &st) != 0) return ioerr("stat");
    gstate_t g = { pat, 0, 0, 0 };
    if (S_ISDIR(st.st_mode)) grep_walk(real, 0, &g); else grep_file(real, &g);
    if (g.matches == 0) printf("no matches in %ld files\n", g.files);
    else if (g.hit_cap) printf("[stopped at %ld matches; narrow the search]\n", cap_matches);
    else if (g.files >= cap_files) printf("[stopped after %ld files; narrow the search]\n", cap_files);
    return 0;
}
static int validate_write(const char *verb, const char *p, const char *text, char *real, int *exists) {
    if (!allowed(verb)) return refuse("this tool is not allowed by the permissions file");
    if ((long)strlen(text) > cap_write) { printf("REFUSED too long: %ld bytes, the limit is %ld\n", (long)strlen(text), cap_write); return 3; }
    const char *why = resolve_new(p, real, exists); if (why) return refuse(why);
    if (!strcmp(verb, "write") && *exists) return refuse("the file exists (say replace to overwrite it; the old text is kept as .hai-bak)");
    if (!strcmp(verb, "replace") && !*exists) return refuse("the file does not exist (say write to create it)");
    struct stat st; if (*exists && (stat(real, &st) != 0 || !S_ISREG(st.st_mode))) return refuse("not a regular file");
    return 0;
}
static int write_all(int fd, const char *t, size_t n) { while (n) { ssize_t w = write(fd, t, n); if (w < 0) { if (errno == EINTR) continue; return -1; } t += w; n -= (size_t)w; } return 0; }
static int do_write(const char *verb, const char *p, const char *text, int dry) {
    char real[PL]; int exists; int rc = validate_write(verb, p, text, real, &exists); if (rc) return rc;
    if (dry) { printf("OK would %s %ld bytes %s %s\n", verb, (long)strlen(text), !strcmp(verb, "write") ? "to new file" : "over", rel_of(real)); return 0; }
    if (!strcmp(verb, "write")) {
        int fd = open(real, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644); if (fd < 0) return ioerr("create");
        if (write_all(fd, text, strlen(text)) != 0) { close(fd); return ioerr("write"); }
        close(fd); printf("wrote %ld bytes to %s\n", (long)strlen(text), rel_of(real)); return 0;
    }
    char bak[PL], tmp[PL];
    if (pf(bak, sizeof bak, "%s.hai-bak", real) || pf(tmp, sizeof tmp, "%s.hai-tmp", real)) return refuse("the path is too long for a backup name");
    int in = open(real, O_RDONLY | O_NOFOLLOW); if (in < 0) return ioerr("open old");
    int bf = open(bak, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644); if (bf < 0) { close(in); return ioerr("backup"); }
    char b[8192]; ssize_t n; long copied = 0;
    while ((n = read(in, b, sizeof b)) > 0) { if (write_all(bf, b, (size_t)n) != 0) { close(in); close(bf); return ioerr("backup write"); } copied += n; }
    close(in); close(bf);
    int tf = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644); if (tf < 0) return ioerr("temp");
    if (write_all(tf, text, strlen(text)) != 0) { close(tf); unlink(tmp); return ioerr("write"); }
    close(tf);
    if (rename(tmp, real) != 0) { unlink(tmp); return ioerr("rename"); }
    printf("replaced %s with %ld bytes (the old %ld bytes are in %s.hai-bak)\n", rel_of(real), (long)strlen(text), copied, rel_of(real)); return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: hai_tool <perms.pdl> <root> read|ls|grep|write|replace|check ...\n"); return 2; }
    const char *verb = argv[3];
    if (!load_perms(argv[1])) { printf("REFUSED no permissions file: every tool is off\n"); return 3; }
    char *rr = realpath(argv[2], g_root);
    if (!rr) return refuse("the sandbox root does not exist");
    struct stat rs; if (stat(g_root, &rs) != 0 || !S_ISDIR(rs.st_mode)) return refuse("the sandbox root is not a folder");
    int depth = 0; for (const char *c = g_root; *c; c++) if (*c == '/') depth++;
    if (depth < 2) return refuse("the sandbox root is too shallow (it must be at least two levels deep)");
    if (has_denied(g_root)) return refuse("the sandbox root is on the deny list (private data)");
    if (!strcmp(verb, "check")) {
        if (argc != 7 || (strcmp(argv[4], "write") && strcmp(argv[4], "replace"))) { fprintf(stderr, "usage: ... check write|replace <path> <text>\n"); return 2; }
        return do_write(argv[4], argv[5], argv[6], 1);
    }
    if (!strcmp(verb, "read") || !strcmp(verb, "ls") || !strcmp(verb, "grep")) {
        if (!allowed(verb)) return refuse("this tool is not allowed by the permissions file");
        if (!strcmp(verb, "read")) { if (argc != 5) { fprintf(stderr, "usage: ... read <path>\n"); return 2; } return do_read(argv[4]); }
        if (!strcmp(verb, "ls")) { if (argc > 5) { fprintf(stderr, "usage: ... ls [<path>]\n"); return 2; } return do_ls(argc == 5 ? argv[4] : ""); }
        if (argc < 5 || argc > 6) { fprintf(stderr, "usage: ... grep <pattern> [<path>]\n"); return 2; }
        return do_grep(argv[4], argc == 6 ? argv[5] : "");
    }
    if (!strcmp(verb, "write") || !strcmp(verb, "replace")) {
        if (argc != 6) { fprintf(stderr, "usage: ... %s <path> <text>\n", verb); return 2; }
        return do_write(verb, argv[4], argv[5], 0);
    }
    fprintf(stderr, "unknown verb %s\n", verb); return 2;
}
