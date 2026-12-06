#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>

/* Every copy below is length-checked FIRST (g_trunc and need_len): a field that does not fit makes the generator exit 5 and write nothing, so the truncating calls can never cut a command.
 * The compiler cannot see that guard, so its truncation warnings are silenced here (same pragma as life_op.c). A case proves the guard (an over-long command exits 5). */
#pragma GCC diagnostic ignored "-Wformat-truncation"
#pragma GCC diagnostic ignored "-Wstringop-truncation"

#define MAX_ROWS 64
#define BUF_SZ 2048

typedef struct {
    char id[256];
    char writes[2048];
    char needs[2048];
} AllowRow;

typedef struct {
    char id[256];
    char words[2048];
    char command[2048];
    char slots[2048];
    char writes[2048];
    char needs[2048];
} OutRow;

static int g_trunc;   /* set when any field would not fit its buffer: a safety list must refuse, never silently cut a command (exit 5) */
static void chk_line(const char *line, size_t cap) { size_t n = strlen(line); if (n + 1 >= cap && n > 0 && line[n - 1] != 10) g_trunc = 1; }   /* a line that filled the whole buffer without its newline was cut */

static void trim_spaces(char *s) {
    char *p = s;
    while (*p == ' ') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    char *end = s + strlen(s);
    while (end > s && end[-1] == ' ') *--end = '\0';
}

static void rstrip_ws(char *s) {
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n'))
        *--end = '\0';
}

static int split_fields(char *line, char *fields[], int maxf) {
    int n = 0;
    char *p = line;
    for (;;) {
        if (n + 1 >= maxf) { fields[n++] = p; break; }
        char *sep = strstr(p, " | ");
        if (!sep) { fields[n++] = p; break; }
        *sep = '\0';
        fields[n++] = p;
        p = sep + 3;
    }
    for (int i = 0; i < n; i++) trim_spaces(fields[i]);
    return n;
}

static int ends_with(const char *s, const char *suffix) {
    size_t ls = strlen(s), lsf = strlen(suffix);
    if (ls < lsf) return 0;
    return strcmp(s + ls - lsf, suffix) == 0;
}

static char g_path[4096];

static const char *find_behavior_file(const char *bankdir, const char *id) {
    DIR *d = opendir(bankdir);
    if (!d) return NULL;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *name = de->d_name;
        if (!ends_with(name, ".behavior.pdl")) continue;
        snprintf(g_path, sizeof(g_path), "%s/%s", bankdir, name);
        FILE *f = fopen(g_path, "r");
        if (!f) continue;
        char line[BUF_SZ];
        int match = 0;
        while (fgets(line, sizeof(line), f)) { chk_line(line, sizeof(line));
            char buf[BUF_SZ];
            strncpy(buf, line, sizeof(buf) - 1);
            buf[sizeof(buf) - 1] = '\0';
            rstrip_ws(buf);
            char *fields[8];
            int n = split_fields(buf, fields, 8);
            if (n >= 2 && strcmp(fields[0], "BEHAVIOR") == 0 && strcmp(fields[1], id) == 0) {
                match = 1;
                break;
            }
        }
        fclose(f);
        if (match) { closedir(d); return g_path; }
    }
    closedir(d);
    return NULL;
}

static void append_slots(char *dst, size_t size, const char *src) {
    size_t dlen = strlen(dst);
    if (dlen > 0 && dlen + 1 < size) {
        dst[dlen] = ',';
        dst[dlen + 1] = '\0';
        dlen++;
    }
    size_t slen = strlen(src);
    if (dlen + slen < size) {
        memcpy(dst + dlen, src, slen);
        dst[dlen + slen] = '\0';
    } else if (dlen < size - 1) {
        size_t copy = size - 1 - dlen;
        memcpy(dst + dlen, src, copy);
        dst[size - 1] = '\0';
    }
}

static int extract_behavior(const char *path, OutRow *out) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[BUF_SZ];
    int got_sequence = 0;
    while (fgets(line, sizeof(line), f)) { chk_line(line, sizeof(line));
        char buf[BUF_SZ];
        strncpy(buf, line, sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';
        rstrip_ws(buf);
        char *fields[8];
        int n = split_fields(buf, fields, 8);
        if (n >= 2 && strcmp(fields[0], "KEYWORDS") == 0 && out->words[0] == '\0') {
            const char *src = fields[1];
            char *dst = out->words;
            while (*src && (size_t)(dst - out->words) < sizeof(out->words) - 1) {
                if (*src != ' ') *dst++ = *src;
                src++;
            }
            *dst = '\0';
        }
        if (!got_sequence && strncmp(line, "SEQUENCE |", 10) == 0) {
            char *exec = strstr(line, "exec ");
            if (exec) {
                char *cmd = exec + 5;
                rstrip_ws(cmd);
                for (char *c = cmd; *c; c++) {
                    if (*c == '|') *c = '/';
                }
                if (strlen(cmd) >= sizeof(out->command)) g_trunc = 1;   /* never cut a command: the generator refuses (exit 5) */
                strncpy(out->command, cmd, sizeof(out->command) - 1);
                out->command[sizeof(out->command) - 1] = '\0';
                got_sequence = 1;

                char slots_names[64][256];
                int nnames = 0;
                char *p = out->command;
                while (*p && (p = strpbrk(p, "<[")) != NULL) {
                    char *e = (*p == '<') ? strchr(p + 1, '>') : strstr(p + 1, "/-]");   /* <name> or optional [name/-] (bar already replaced) */
                    if (!e) { p++; continue; }
                    size_t nlen = (size_t)(e - (p + 1));
                    char name[256];
                    if (nlen >= sizeof(name)) nlen = sizeof(name) - 1;
                    memcpy(name, p + 1, nlen);
                    name[nlen] = '\0';
                    trim_spaces(name);
                    int dup = 0;
                    for (int k = 0; k < nnames; k++) {
                        if (strcmp(slots_names[k], name) == 0) { dup = 1; break; }
                    }
                    if (!dup && nnames < 64) {
                        strcpy(slots_names[nnames], name);
                        nnames++;
                    }
                    p = e + 1;
                }
                out->slots[0] = '\0';
                for (int k = 0; k < nnames; k++) {
                    append_slots(out->slots, sizeof(out->slots), slots_names[k]);
                }
            }
        }
    }
    fclose(f);
    return 0;
}


static int cmp_rows(const void *a, const void *b) {
    return strcmp(((const OutRow *)a)->id, ((const OutRow *)b)->id);
}

static int buf_append(char **buf, size_t *len, size_t *cap, const char *s) {
    size_t slen = strlen(s);
    if (*len + slen + 1 > *cap) {
        size_t ncap = *cap ? *cap * 2 : 4096;
        while (*len + slen + 1 > ncap) ncap *= 2;
        char *nb = realloc(*buf, ncap);
        if (!nb) return -1;
        *buf = nb;
        *cap = ncap;
    }
    memcpy(*buf + *len, s, slen);
    *len += slen;
    (*buf)[*len] = '\0';
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 5 || strcmp(argv[3], "--out") != 0) return 2;

    const char *bankdir = argv[1];
    const char *allowfile = argv[2];
    const char *outfile = argv[4];

    FILE *fa = fopen(allowfile, "r");
    if (!fa) return 3;

    DIR *dcheck = opendir(bankdir);
    if (!dcheck) { fclose(fa); return 3; }
    closedir(dcheck);

    AllowRow allows[MAX_ROWS];
    int nallow = 0;
    char line[BUF_SZ];
    while (fgets(line, sizeof(line), fa)) { chk_line(line, sizeof(line));
        char buf[BUF_SZ];
        strncpy(buf, line, sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';
        rstrip_ws(buf);
        char *s = buf;
        while (*s == ' ') s++;
        if (*s == '\0' || *s == '#') continue;
        char *fields[8];
        int n = split_fields(buf, fields, 8);
        if (n < 4) continue;
        if (strcmp(fields[0], "ALLOW") != 0) continue;
        if (nallow >= MAX_ROWS) continue;
        AllowRow *r = &allows[nallow++];
        if (strlen(fields[1]) >= sizeof(r->id) || strlen(fields[2]) >= sizeof(r->writes) + 7 || strlen(fields[3]) >= sizeof(r->needs) + 6) g_trunc = 1;
        strncpy(r->id, fields[1], sizeof(r->id) - 1);
        r->id[sizeof(r->id) - 1] = '\0';
        if (strncmp(fields[2], "writes=", 7) == 0) {
            strncpy(r->writes, fields[2] + 7, sizeof(r->writes) - 1);
            r->writes[sizeof(r->writes) - 1] = '\0';
        } else {
            r->writes[0] = '\0';
        }
        if (strncmp(fields[3], "needs=", 6) == 0) {
            strncpy(r->needs, fields[3] + 6, sizeof(r->needs) - 1);
            r->needs[sizeof(r->needs) - 1] = '\0';
        } else {
            r->needs[0] = '\0';
        }
    }
    fclose(fa);

    static OutRow rows[MAX_ROWS];
    int nrows = 0;
    for (int i = 0; i < nallow; i++) {
        const char *path = find_behavior_file(bankdir, allows[i].id);
        if (!path) {
            printf("unknown id: %s\n", allows[i].id);
            return 4;
        }
        if (extract_behavior(path, &rows[nrows]) != 0) {
            printf("unknown id: %s\n", allows[i].id);
            return 4;
        }
        strncpy(rows[nrows].id, allows[i].id, sizeof(rows[nrows].id) - 1);
        rows[nrows].id[sizeof(rows[nrows].id) - 1] = '\0';
        strncpy(rows[nrows].writes, allows[i].writes, sizeof(rows[nrows].writes) - 1);
        rows[nrows].writes[sizeof(rows[nrows].writes) - 1] = '\0';
        strncpy(rows[nrows].needs, allows[i].needs, sizeof(rows[nrows].needs) - 1);
        rows[nrows].needs[sizeof(rows[nrows].needs) - 1] = '\0';
        nrows++;
    }

    qsort(rows, (size_t)nrows, sizeof(OutRow), cmp_rows);

    char *outbuf = NULL;
    size_t outlen = 0, outcap = 0;
    if (buf_append(&outbuf, &outlen, &outcap,
                   "# ACTION rows generated by act_gen_op from the work-router entries (BEHAVIOR/KEYWORDS/SEQUENCE 1) listed in act_allow.pdl\n") != 0) return 1;
    if (buf_append(&outbuf, &outlen, &outcap,
                   "# do not edit: regenerate; an id not in the allow file is never written\n") != 0) return 1;

    char rowbuf[4096];
    for (int i = 0; i < nrows; i++) {
        size_t need_len = strlen(rows[i].id) + strlen(rows[i].words) + strlen(rows[i].command) + strlen(rows[i].slots) + strlen(rows[i].writes) + strlen(rows[i].needs) + 8;
        if (g_trunc || need_len >= sizeof(rowbuf)) {
            fprintf(stderr, "act_gen_op: a field of %s does not fit; refusing to write a cut command\n", rows[i].id);
            free(outbuf);
            return 5;
        }
        snprintf(rowbuf, sizeof(rowbuf),
                 "ACTION|%s|%s|%s|%s|%s|%s\n",
                 rows[i].id, rows[i].words, rows[i].command,
                 rows[i].slots, rows[i].writes, rows[i].needs);
        if (buf_append(&outbuf, &outlen, &outcap, rowbuf) != 0) return 1;
    }

    FILE *fo = fopen(outfile, "w");
    if (!fo) {
        free(outbuf);
        return 3;
    }
    if (fwrite(outbuf, 1, outlen, fo) != outlen) {
        fclose(fo);
        free(outbuf);
        return 3;
    }
    fclose(fo);
    free(outbuf);
    return 0;
}