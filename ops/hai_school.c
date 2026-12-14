/* hai_school - run a school grade over hai's append-only ledger.
 *   hai_school lesson <datadir> <curr> <ledger> <gradeN> <Course> <unitK>
 *   hai_school lesson <datadir> <curr> <ledger> <gradeN> <Course> <unitK>
 *   hai_school quiz   <datadir> <curr> <ledger> <gradeN> <Course> <unitK>
 *   hai_school test   <datadir> <curr> <ledger> <gradeN> <Course>
 *   hai_school final  <datadir> <curr> <ledger> <gradeN>
 *   hai_school gate   <datadir> <curr> <ledger> <gradeN>
 *   hai_school report <datadir> <curr> <ledger> <gradeN>
 * Input: <curr>/<gradeN>/<Course>/unitK.lesson.pdl (DEFINE | word | meaning); unitK.quiz.pdl
 *   (ITEM | id | word | optA | optB | optC | optD); unitK.quiz.key.pdl (KEY | id | letter);
 *   per course test.pdl/test.key.pdl; per grade final.pdl/final.key.pdl; '#' comments and blank
 *   lines are skipped; rows split on " | " (or "|"); fields trimmed. Ledger rows appended:
 *   DEFINE|ts|word|meaning|lesson  LESSON|ts|grade|course|unit  QUIZ|ts|grade|course|unit|correct|total|set
 *   TEST|ts|grade|course|correct|total|set  FINAL|ts|grade|correct|total|set  PASS|ts|grade   (ts = time(NULL))
 *   Retakes (book 28 section 5): attempt 1 uses item set A, attempt 2 set B, then they alternate; a passed quiz or
 *   test refuses a new attempt (exit 8). Set B files: unitK.quiz.B.pdl, unitK.quiz.key.B.pdl, test.B.pdl, test.key.B.pdl.
 * Output: QUIZ grade course unit c/t P% PASS|FAIL ; TEST grade course c/t P% PASS|FAIL ;
 *   FINAL grade c/t P% PASS|FAIL ; PASSED grade | NOT PASSED grade | already loaded ;
 *   report adds status: PASSED | status: NOT PASSED. Errors: one line on stderr.
 * Pass marks: unit quiz 70, course test 75, final 75 (pass when correct*100 >= mark*total); percent integer.
 * Exit: 0 ok, 2 usage or missing file, 3 write failed, 4 prerequisite missing, 6 gate not passed, 7 the lesson would overflow the chat bank (HAI_TAUGHT_MAX; nothing written), 8 the quiz or test already passed (no retake).
 * Build: gcc -std=gnu11 -Wall -Wextra -O2 -I. -o hai_school ops/hai_school.c ops/hai_chat_core.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <dirent.h>
#include <stdarg.h>
#include <unistd.h>
#include <sys/stat.h>
#include "hai_chat_core.h"

#define MAXN 256
#define PLEN 4096
#define BANKLEN 524288   /* the bank listing read for scoring: 1024 words x up to ~230 bytes fits; a full buffer is refused, never read short */

typedef struct { char word[128], meaning[512]; } define_t;
typedef struct { char id[128], word[128], opt[4][512]; } item_t;
typedef struct { char id[128], letter[32]; } skey_t;
typedef struct { char word[128], meaning[512]; } taught_t;
typedef struct { char grade[64], course[256], unit[64]; } lesson_t;
typedef struct { char grade[64], course[256], unit[64]; int correct, total; long order; int attempts; } quiz_t;
typedef struct { char grade[64], course[256]; int correct, total; long order; int attempts; } test_t;
typedef struct { char grade[64]; int correct, total; long order; int attempts; } final_t;
/* 2026-12-13 reading check (book 29): a READ row is a passage LOOKUP, not comprehension. It never changes the gate. */
typedef struct { char grade[64], course[256], unit[64]; int correct, total; long order; int attempts; } read_t;
/* 2026-12-13 talk check: the unit's terms asked through the REAL chat path (hai_chat_turn) in natural phrasings. A TALK row never changes the gate (yet). */
typedef struct { char grade[64], course[256], unit[64]; int correct, total; long order; } talk_t;
typedef struct { lesson_t lesson[MAXN]; int nl; quiz_t quiz[MAXN]; int nq; test_t test[MAXN]; int nt; final_t fin[MAXN]; int nf; long seq; read_t reads[MAXN]; int nrd; talk_t talks[MAXN]; int ntk; } ledger_t;

static int fail(int code, const char *msg) { fprintf(stderr, "hai_school: %s\n", msg); return code; }
static void cp(char *d, size_t cap, const char *s) { snprintf(d, cap, "%s", s ? s : ""); }
static int pf(char *d, size_t cap, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int n = vsnprintf(d, cap, fmt, ap); va_end(ap);
    return n < 0 || (size_t)n >= cap;
}
static void clean(char *d, size_t cap, const char *s) {
    size_t k = 0; if (!s) s = "";
    for (; s[k] && k + 1 < cap; k++) { char c = s[k]; d[k] = (c == '|' || c == '\n' || c == '\r') ? ' ' : c; }
    d[k] = 0;
}
static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s); while (e > s && isspace((unsigned char)e[-1])) *--e = 0; return s;
}
static int split_sep(char *line, char **f, int max, const char *sep) {
    if (max <= 0) return 0;
    size_t sl = strlen(sep); int n = 0; char *p = line; f[n++] = p;
    while (n < max) { char *q = strstr(p, sep); if (!q) break; *q = 0; p = q + sl; f[n++] = p; }
    for (int i = 0; i < n; i++) f[i] = trim(f[i]);
    return n;
}
static int split_row(char *line, char **f, int max) {
    if (strstr(line, " | ")) return split_sep(line, f, max, " | ");
    return split_sep(line, f, max, "|");
}
static int readable(const char *path) { FILE *f = fopen(path, "r"); if (!f) return 0; fclose(f); return 1; }
static int is_dir(const char *path) { struct stat st; return stat(path, &st) == 0 && S_ISDIR(st.st_mode); }

static int append_row(const char *ledger, const char *fmt, ...) {
    FILE *f = fopen(ledger, "a"); if (!f) return 0;
    va_list ap; va_start(ap, fmt); int n = vfprintf(f, fmt, ap); va_end(ap);
    int bad = n < 0 || fclose(f) != 0; return !bad;
}

static int find_lesson(const ledger_t *L, const char *g, const char *c, const char *u) {
    for (int i = 0; i < L->nl; i++) if (!strcmp(L->lesson[i].grade, g) && !strcmp(L->lesson[i].course, c) && !strcmp(L->lesson[i].unit, u)) return i;
    return -1;
}
static const quiz_t *find_quiz(const ledger_t *L, const char *g, const char *c, const char *u) {
    for (int i = 0; i < L->nq; i++) if (!strcmp(L->quiz[i].grade, g) && !strcmp(L->quiz[i].course, c) && !strcmp(L->quiz[i].unit, u)) return &L->quiz[i];
    return NULL;
}
static const test_t *find_test(const ledger_t *L, const char *g, const char *c) {
    for (int i = 0; i < L->nt; i++) if (!strcmp(L->test[i].grade, g) && !strcmp(L->test[i].course, c)) return &L->test[i];
    return NULL;
}
static const final_t *find_final(const ledger_t *L, const char *g) {
    for (int i = 0; i < L->nf; i++) if (!strcmp(L->fin[i].grade, g)) return &L->fin[i];
    return NULL;
}
static const read_t *find_read(const ledger_t *L, const char *g, const char *c, const char *u) {
    for (int i = 0; i < L->nrd; i++) if (!strcmp(L->reads[i].grade, g) && !strcmp(L->reads[i].course, c) && !strcmp(L->reads[i].unit, u)) return &L->reads[i];
    return NULL;
}
static const talk_t *find_talk(const ledger_t *L, const char *g, const char *c, const char *u) {
    for (int i = 0; i < L->ntk; i++) if (!strcmp(L->talks[i].grade, g) && !strcmp(L->talks[i].course, c) && !strcmp(L->talks[i].unit, u)) return &L->talks[i];
    return NULL;
}
static void scan_ledger(const char *ledger, ledger_t *L) {
    FILE *fp = fopen(ledger, "r"); if (!fp) return;
    char buf[PLEN];
    while (fgets(buf, sizeof buf, fp)) {
        buf[strcspn(buf, "\r\n")] = 0;
        char *t = trim(buf); if (!*t || *t == '#') continue;
        char *f[12]; int nf = split_row(t, f, 12); if (!nf) continue;
        long ord = ++L->seq;
        if (!strcmp(f[0], "LESSON") && nf >= 5) {
            if (find_lesson(L, f[2], f[3], f[4]) >= 0) continue;
            if (L->nl < MAXN) { lesson_t *x = &L->lesson[L->nl++]; cp(x->grade, sizeof x->grade, f[2]); cp(x->course, sizeof x->course, f[3]); cp(x->unit, sizeof x->unit, f[4]); }
        } else if (!strcmp(f[0], "QUIZ") && nf >= 7) {
            int k = -1; for (int i = 0; i < L->nq; i++) if (!strcmp(L->quiz[i].grade, f[2]) && !strcmp(L->quiz[i].course, f[3]) && !strcmp(L->quiz[i].unit, f[4])) k = i;
            if (k < 0 && L->nq < MAXN) { k = L->nq++; quiz_t *x = &L->quiz[k]; cp(x->grade, sizeof x->grade, f[2]); cp(x->course, sizeof x->course, f[3]); cp(x->unit, sizeof x->unit, f[4]); }
            if (k >= 0) { L->quiz[k].correct = atoi(f[5]); L->quiz[k].total = atoi(f[6]); L->quiz[k].order = ord; L->quiz[k].attempts++; }
        } else if (!strcmp(f[0], "TEST") && nf >= 6) {
            int k = -1; for (int i = 0; i < L->nt; i++) if (!strcmp(L->test[i].grade, f[2]) && !strcmp(L->test[i].course, f[3])) k = i;
            if (k < 0 && L->nt < MAXN) { k = L->nt++; test_t *x = &L->test[k]; cp(x->grade, sizeof x->grade, f[2]); cp(x->course, sizeof x->course, f[3]); }
            if (k >= 0) { L->test[k].correct = atoi(f[4]); L->test[k].total = atoi(f[5]); L->test[k].order = ord; L->test[k].attempts++; }
        } else if (!strcmp(f[0], "READ") && nf >= 7) {
            int k = -1; for (int i = 0; i < L->nrd; i++) if (!strcmp(L->reads[i].grade, f[2]) && !strcmp(L->reads[i].course, f[3]) && !strcmp(L->reads[i].unit, f[4])) k = i;
            if (k < 0 && L->nrd < MAXN) { k = L->nrd++; read_t *x = &L->reads[k]; cp(x->grade, sizeof x->grade, f[2]); cp(x->course, sizeof x->course, f[3]); cp(x->unit, sizeof x->unit, f[4]); }
            if (k >= 0) { L->reads[k].correct = atoi(f[5]); L->reads[k].total = atoi(f[6]); L->reads[k].order = ord; L->reads[k].attempts++; }
        } else if (!strcmp(f[0], "TALK") && nf >= 7) {
            int k = -1; for (int i = 0; i < L->ntk; i++) if (!strcmp(L->talks[i].grade, f[2]) && !strcmp(L->talks[i].course, f[3]) && !strcmp(L->talks[i].unit, f[4])) k = i;
            if (k < 0 && L->ntk < MAXN) { k = L->ntk++; talk_t *x = &L->talks[k]; cp(x->grade, sizeof x->grade, f[2]); cp(x->course, sizeof x->course, f[3]); cp(x->unit, sizeof x->unit, f[4]); }
            if (k >= 0) { L->talks[k].correct = atoi(f[5]); L->talks[k].total = atoi(f[6]); L->talks[k].order = ord; }
        } else if (!strcmp(f[0], "FINAL") && nf >= 5) {
            int k = -1; for (int i = 0; i < L->nf; i++) if (!strcmp(L->fin[i].grade, f[2])) k = i;
            if (k < 0 && L->nf < MAXN) { k = L->nf++; final_t *x = &L->fin[k]; cp(x->grade, sizeof x->grade, f[2]); }
            if (k >= 0) { L->fin[k].correct = atoi(f[3]); L->fin[k].total = atoi(f[4]); L->fin[k].order = ord; L->fin[k].attempts++; }
        }
    }
    fclose(fp);
}
static ledger_t *read_ledger(const char *path) { ledger_t *L = calloc(1, sizeof *L); if (L) scan_ledger(path, L); return L; }

static int load_define(const char *path, define_t *defs, int max, int *n) {
    FILE *fp = fopen(path, "r"); if (!fp) return 2;
    char buf[PLEN]; *n = 0;
    while (fgets(buf, sizeof buf, fp)) {
        buf[strcspn(buf, "\r\n")] = 0;
        char *t = trim(buf); if (!*t || *t == '#') continue;
        char *f[8]; int nf = split_row(t, f, 8); if (!nf || strcmp(f[0], "DEFINE")) continue;
        if (nf < 3 || *n >= max) { fclose(fp); return 2; }
        cp(defs[*n].word, sizeof defs[*n].word, f[1]); cp(defs[*n].meaning, sizeof defs[*n].meaning, f[2]); (*n)++;
    }
    fclose(fp); return 0;
}
static int read_items(const char *path, item_t *items, int max, int *n) {
    FILE *fp = fopen(path, "r"); if (!fp) return 2;
    char buf[PLEN]; *n = 0;
    while (fgets(buf, sizeof buf, fp)) {
        buf[strcspn(buf, "\r\n")] = 0;
        char *t = trim(buf); if (!*t || *t == '#') continue;
        char *f[12]; int nf = split_row(t, f, 12); if (!nf || strcmp(f[0], "ITEM")) continue;
        if (nf < 7 || *n >= max) { fclose(fp); return 2; }
        item_t *it = &items[(*n)++]; cp(it->id, sizeof it->id, f[1]); cp(it->word, sizeof it->word, f[2]);
        for (int j = 0; j < 4; j++) cp(it->opt[j], sizeof it->opt[j], f[3 + j]);
    }
    fclose(fp); return 0;
}
static int read_keys(const char *path, skey_t *keys, int max, int *n) {
    FILE *fp = fopen(path, "r"); if (!fp) return 2;
    char buf[PLEN]; *n = 0;
    while (fgets(buf, sizeof buf, fp)) {
        buf[strcspn(buf, "\r\n")] = 0;
        char *t = trim(buf); if (!*t || *t == '#') continue;
        char *f[8]; int nf = split_row(t, f, 8); if (!nf || strcmp(f[0], "KEY")) continue;
        if (nf < 3 || *n >= max) { fclose(fp); return 2; }
        skey_t *k = &keys[(*n)++]; cp(k->id, sizeof k->id, f[1]); cp(k->letter, sizeof k->letter, f[2]);
    }
    fclose(fp); return 0;
}

static const skey_t *find_key(const skey_t *keys, int n, const char *id) {
    for (int i = 0; i < n; i++) if (!strcmp(keys[i].id, id)) return &keys[i];
    return NULL;
}
static int answer_letter(const taught_t *taught, int nt, const char *word, char (*opt)[512]) {
    const char *meaning = NULL;
    for (int i = 0; i < nt; i++) if (!strcmp(taught[i].word, word)) { meaning = taught[i].meaning; break; }
    if (!meaning) return 0;
    for (int j = 0; j < 4; j++) if (!strcmp(opt[j], meaning)) return 'A' + j;
    return 0;
}
static int score_files(const char *datadir, const char *ledger, const char *itemfile, const char *keyfile, int *correct, int *total) {
    item_t *items = calloc(MAXN, sizeof *items); skey_t *keys = calloc(MAXN, sizeof *keys); taught_t *taught = calloc(HAI_TAUGHT_MAX, sizeof *taught);   /* NOT MAXN: that table silently dropped every word after the 256th (found 2026-12-13, both grades in one ledger) */
    char *bank = malloc(BANKLEN); int ni = 0, nk = 0, ntaught = 0; int rc = 2; *correct = *total = 0;
    if (!items || !keys || !taught || !bank) goto done;
    if (read_items(itemfile, items, MAXN, &ni)) goto done;
    if (read_keys(keyfile, keys, MAXN, &nk)) goto done;
    bank[0] = 0;
    hai_chat_bank(datadir, ledger, bank, BANKLEN);   /* read only: replay, never a chat turn */
    if (strlen(bank) >= BANKLEN - 2) goto done;       /* a full buffer may have cut the listing: refuse (rc 2), do not score on a short bank */
    for (char *p = bank; *p; ) {                     /* TAUGHT|word|meaning|marked|trust */
        char *nl = strchr(p, '\n'); if (nl) *nl = 0;
        char *f[8]; int nf = split_row(p, f, 8);
        if (nf >= 4 && !strcmp(f[0], "TAUGHT") && ntaught < HAI_TAUGHT_MAX) { cp(taught[ntaught].word, sizeof taught[ntaught].word, f[1]); cp(taught[ntaught].meaning, sizeof taught[ntaught].meaning, f[2]); ntaught++; }
        p = nl ? nl + 1 : p + strlen(p);
    }
    for (int i = 0; i < ni; i++) {
        int letter = answer_letter(taught, ntaught, items[i].word, items[i].opt);
        const skey_t *k = find_key(keys, nk, items[i].id); char got[2]; got[0] = (char)letter; got[1] = 0;
        if (letter && k && k->letter[0] && !strcmp(got, k->letter)) (*correct)++;
        (*total)++;
    }
    rc = 0;
done:
    free(items); free(keys); free(taught); free(bank); return rc;
}

/* One authority for every pass rule: the gate and the printed lines both call passes(), so a change to a mark cannot split them. */
#define QUIZ_MARK 70
#define TEST_MARK 75
#define FINAL_MARK 75
static int percent(int correct, int total) { return total ? correct * 100 / total : 0; }
static int passes(int correct, int total, int mark) { return correct * 100 >= mark * total; }
static int quiz_ok(const quiz_t *q) { return passes(q->correct, q->total, QUIZ_MARK); }
static int test_ok(const test_t *t) { return passes(t->correct, t->total, TEST_MARK); }
static int final_ok(const final_t *f) { return passes(f->correct, f->total, FINAL_MARK); }
static void print_quiz(const char *g, const char *c, const char *u, int correct, int total) { printf("QUIZ %s %s %s %d/%d %d%% %s\n", g, c, u, correct, total, percent(correct, total), passes(correct, total, QUIZ_MARK) ? "PASS" : "FAIL"); }
static void print_test(const char *g, const char *c, int correct, int total) { printf("TEST %s %s %d/%d %d%% %s\n", g, c, correct, total, percent(correct, total), passes(correct, total, TEST_MARK) ? "PASS" : "FAIL"); }
static void print_final(const char *g, int correct, int total) { printf("FINAL %s %d/%d %d%% %s\n", g, correct, total, percent(correct, total), passes(correct, total, FINAL_MARK) ? "PASS" : "FAIL"); }

static int cmpstr(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }
static int scan_courses(const char *grade_path, char courses[][256], int max, int *n) {
    DIR *d = opendir(grade_path); if (!d) return -1;
    struct dirent *e; *n = 0;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || *n >= max) continue;
        char full[PLEN]; if (pf(full, sizeof full, "%s/%s", grade_path, e->d_name)) continue;
        if (!is_dir(full)) continue;
        if (strlen(e->d_name) >= 256) continue;
        cp(courses[*n], 256, e->d_name); (*n)++;
    }
    closedir(d); qsort(courses, (size_t)*n, sizeof courses[0], cmpstr); return 0;
}
static int scan_units(const char *course_path, char units[][64], int max, int *n) {
    const char *suf = ".lesson.pdl"; size_t sl = strlen(suf);
    DIR *d = opendir(course_path); if (!d) return -1;
    struct dirent *e; *n = 0;
    while ((e = readdir(d)) != NULL) {
        if (*n >= max) continue;
        const char *name = e->d_name; size_t nl = strlen(name); size_t k = nl - sl;
        if (nl <= 4 + sl || strncmp(name, "unit", 4) || strcmp(name + nl - sl, suf)) continue;
        if (k < sizeof units[0]) { memcpy(units[*n], name, k); units[*n][k] = 0; (*n)++; }
    }
    closedir(d); qsort(units, (size_t)*n, sizeof units[0], cmpstr); return 0;
}

static int grade_passed(const ledger_t *L, const char *grade, const char *grade_path) {
    char courses[MAXN][256]; int nc = 0;
    if (scan_courses(grade_path, courses, MAXN, &nc) != 0) return 0;
    for (int ci = 0; ci < nc; ci++) {
        char course_path[PLEN]; if (pf(course_path, sizeof course_path, "%s/%s", grade_path, courses[ci])) return 0;
        char units[MAXN][64]; int nu = 0; scan_units(course_path, units, MAXN, &nu);
        for (int ui = 0; ui < nu; ui++) { const quiz_t *q = find_quiz(L, grade, courses[ci], units[ui]); if (!q || !quiz_ok(q)) return 0;
            /* 2026-12-13: conversation competence counts: the latest TALK of every unit must pass too (the terms asked through the real chat path) */
            const talk_t *tk = find_talk(L, grade, courses[ci], units[ui]); if (!tk || !passes(tk->correct, tk->total, QUIZ_MARK)) return 0; }
        const test_t *t = find_test(L, grade, courses[ci]); if (!t || !test_ok(t)) return 0;
    }
    const final_t *fin = find_final(L, grade); return fin && final_ok(fin);
}
static int grade_paths(const char *curr, const char *grade, char *grade_path, char *course_path, const char *course) {
    if (pf(grade_path, PLEN, "%s/%s", curr, grade)) return 0;
    if (course_path && pf(course_path, PLEN, "%s/%s", grade_path, course)) return 0;
    return 1;
}
static int bad_atom(const char *s) { return !s || !*s || strchr(s, '|') || strchr(s, '\n') || strchr(s, '\r'); }

/* distinct taught words the bank would hold after this lesson: the ledger's DEFINE words plus the new lesson's words.
 * Counting stops at HAI_TAUGHT_MAX + 1 (enough to refuse). The engine keeps one entry per word, so duplicates count once. */
static int words_after(const char *ledger, const define_t *defs, int nd) {
    static char seen[HAI_TAUGHT_MAX + 1][64]; int n = 0;
    #define ADD_WORD(W) do { int hit_ = 0; for (int q_ = 0; q_ < n; q_++) if (!strncmp(seen[q_], (W), 63)) { hit_ = 1; break; } if (!hit_ && n <= HAI_TAUGHT_MAX) { snprintf(seen[n], sizeof seen[n], "%.63s", (W)); n++; } } while (0)
    FILE *fp = fopen(ledger, "r");
    if (fp) {
        char buf[PLEN];
        while (fgets(buf, sizeof buf, fp)) {
            buf[strcspn(buf, "\r\n")] = 0;
            if (strncmp(buf, "DEFINE|", 7)) continue;
            char *f[5]; char work[PLEN]; snprintf(work, sizeof work, "%s", buf);
            /* DEFINE|ts|word|meaning|lesson: the word is field 2 (field 1 is the timestamp) */
            if (split_sep(work, f, 5, "|") >= 3) ADD_WORD(f[2]);
        }
        fclose(fp);
    }
    for (int i = 0; i < nd; i++) { char w[128]; clean(w, sizeof w, defs[i].word); ADD_WORD(w); }
    #undef ADD_WORD
    return n;
}

/* lesson: load a unit's DEFINE rows into hai plus a LESSON marker, unless this unit was already loaded. */
static int verb_lesson(const char *datadir, const char *curr, const char *ledger, const char *grade, const char *course, const char *unit) {
    (void)datadir;
    char grade_path[PLEN], course_path[PLEN]; if (!grade_paths(curr, grade, grade_path, course_path, course)) return fail(2, "path too long");
    char lesson_path[PLEN]; if (pf(lesson_path, sizeof lesson_path, "%s/%s.lesson.pdl", course_path, unit)) return fail(2, "path too long");
    if (!readable(lesson_path)) return fail(2, "no such lesson file");
    ledger_t *L = read_ledger(ledger); if (!L) return fail(2, "out of memory");
    if (find_lesson(L, grade, course, unit) >= 0) { printf("already loaded\n"); free(L); return 0; }
    free(L);
    define_t *defs = calloc(MAXN, sizeof *defs); if (!defs) return fail(2, "out of memory");
    int nd = 0; if (load_define(lesson_path, defs, MAXN, &nd)) { free(defs); return fail(2, "cannot read lesson file (a lesson holds at most 256 terms, and a unit must be readable)"); }
    if (words_after(ledger, defs, nd) > HAI_TAUGHT_MAX) { free(defs); return fail(7, "the bank would hold more than 512 words (the chat keeps at most HAI_TAUGHT_MAX); split the grade before loading this lesson"); }
    long ts = (long)time(NULL); int ok = 1;
    for (int i = 0; i < nd && ok; i++) { char w[128], m[512]; clean(w, sizeof w, defs[i].word); clean(m, sizeof m, defs[i].meaning); ok = append_row(ledger, "DEFINE|%ld|%s|%s|lesson\n", ts, w, m); }
    if (ok) ok = append_row(ledger, "LESSON|%ld|%s|%s|%s\n", ts, grade, course, unit);
    free(defs); return ok ? 0 : fail(3, "write failed");
}

/* retake rule (book 28 section 5): attempt 1 uses item set A, attempt 2 uses set B, then they alternate.
 * set A files are unitK.quiz.pdl / test.pdl; set B files are unitK.quiz.B.pdl / test.B.pdl (and their .key). */
static const char *retake_set(int attempts) { return (attempts % 2) ? "B" : "A"; }
static const char *set_suffix(const char *set) { return set[0] == 'B' ? ".B" : ""; }

/* quiz: score a unit's items against hai's own meanings; append QUIZ; print c/t P% PASS|FAIL; a FAIL is still exit 0.
 * A passed unit refuses a new attempt (exit 8). A retake uses the other item set (see retake_set). */
static int verb_quiz(const char *datadir, const char *curr, const char *ledger, const char *grade, const char *course, const char *unit) {
    char grade_path[PLEN], course_path[PLEN]; if (!grade_paths(curr, grade, grade_path, course_path, course)) return fail(2, "path too long");
    ledger_t *L = read_ledger(ledger); if (!L) return fail(2, "out of memory");
    int have = find_lesson(L, grade, course, unit) >= 0;
    const quiz_t *prev = find_quiz(L, grade, course, unit);
    int attempts = prev ? prev->attempts : 0, passed = prev ? quiz_ok(prev) : 0; free(L);
    if (!have) return fail(4, "lesson not loaded");
    if (passed) return fail(8, "this unit already passed: no retake needed");
    const char *set = retake_set(attempts);
    char itemfile[PLEN], keyfile[PLEN];
    if (pf(itemfile, sizeof itemfile, "%s/%s.quiz%s.pdl", course_path, unit, set_suffix(set)) || pf(keyfile, sizeof keyfile, "%s/%s.quiz.key%s.pdl", course_path, unit, set_suffix(set))) return fail(2, "path too long");
    int correct = 0, total = 0; if (score_files(datadir, ledger, itemfile, keyfile, &correct, &total)) return fail(2, "missing or bad quiz file");
    if (!append_row(ledger, "QUIZ|%ld|%s|%s|%s|%d|%d|%s\n", (long)time(NULL), grade, course, unit, correct, total, set)) return fail(3, "write failed");
    if (attempts) printf("attempt %d, set %s\n", attempts + 1, set);
    print_quiz(grade, course, unit, correct, total); return 0;
}

/* 2026-12-13 reading check (book 29, owner accepted R1-R4): the unit's reading file has ONE PASSAGE row and RQ rows (question and four option words).
 * The READER picks the one option that is a whole word of the passage. If no option, or more than one, is in the passage it ABSTAINS (counted wrong).
 * This is passage LOOKUP, not comprehension: the card says so. A READ row never changes the gate. */
static int is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int same_word(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) { char x = a[i], y = b[i]; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; }
    return 1;
}
/* an option may be a phrase ("primary color"): its words must appear in the passage as consecutive whole words */
static int phrase_in(const char *passage, const char *opt) {
    for (const char *s = passage; *s; s++) {
        if (!is_letter(*s) || (s > passage && is_letter(s[-1]))) continue;
        const char *q = s, *o = opt; int ok = 1, any = 0;
        for (;;) {
            while (*o && !is_letter(*o)) o++;
            if (!*o) break;
            const char *ob = o; while (*o && is_letter(*o)) o++; size_t ol = (size_t)(o - ob); any = 1;
            while (*q && !is_letter(*q)) q++;
            const char *qb = q; while (*q && is_letter(*q)) q++;
            if ((size_t)(q - qb) != ol || !same_word(qb, ob, ol)) { ok = 0; break; }
        }
        if (ok && any) return 1;
    }
    return 0;
}
static int reader_pick(const char *passage, const item_t *it) {
    int hit = -1, nh = 0;
    for (int j = 0; j < 4; j++) if (it->opt[j][0] && phrase_in(passage, it->opt[j])) { hit = j; nh++; }
    return nh == 1 ? hit : -1;
}
static int read_passage(const char *path, char *out, size_t n) {
    FILE *fp = fopen(path, "r"); if (!fp) return 2;
    char buf[PLEN]; int found = 0; out[0] = 0;
    while (fgets(buf, sizeof buf, fp)) {
        buf[strcspn(buf, "\r\n")] = 0;
        char *t = trim(buf); if (!*t || *t == '#') continue;
        char *f[4]; int nf = split_row(t, f, 4); if (!nf || strcmp(f[0], "PASSAGE")) continue;
        if (nf < 3) { fclose(fp); return 2; }
        cp(out, n, f[2]); found = 1;
    }
    fclose(fp); return found ? 0 : 2;
}
static int read_rq(const char *path, item_t *items, int max, int *n) {
    FILE *fp = fopen(path, "r"); if (!fp) return 2;
    char buf[PLEN]; *n = 0;
    while (fgets(buf, sizeof buf, fp)) {
        buf[strcspn(buf, "\r\n")] = 0;
        char *t = trim(buf); if (!*t || *t == '#') continue;
        char *f[8]; int nf = split_row(t, f, 8); if (!nf || strcmp(f[0], "RQ")) continue;
        if (nf < 7 || *n >= max) { fclose(fp); return 2; }
        item_t *it = &items[(*n)++]; cp(it->id, sizeof it->id, f[1]); cp(it->word, sizeof it->word, f[2]);
        for (int j = 0; j < 4; j++) cp(it->opt[j], sizeof it->opt[j], f[3 + j]);
    }
    fclose(fp); return 0;
}
static int read_ok(const read_t *r) { return passes(r->correct, r->total, QUIZ_MARK); }
static void print_read(const char *g, const char *c, const char *u, int correct, int total) { printf("READ %s %s %s %d/%d %d%% %s (passage lookup)\n", g, c, u, correct, total, percent(correct, total), passes(correct, total, QUIZ_MARK) ? "PASS" : "FAIL"); }
/* read: a passage lookup check; set A on the first attempt, set B on the next (same retake rule as the quiz); a passed check refuses a retake (exit 8). */
static int verb_read(const char *datadir, const char *curr, const char *ledger, const char *grade, const char *course, const char *unit) {
    (void)datadir;
    char grade_path[PLEN], course_path[PLEN]; if (!grade_paths(curr, grade, grade_path, course_path, course)) return fail(2, "path too long");
    ledger_t *L = read_ledger(ledger); if (!L) return fail(2, "out of memory");
    int have = find_lesson(L, grade, course, unit) >= 0;
    const read_t *prev = find_read(L, grade, course, unit);
    int attempts = prev ? prev->attempts : 0, passed = prev ? read_ok(prev) : 0; free(L);
    if (!have) return fail(4, "lesson not loaded");
    if (passed) return fail(8, "this reading check already passed: no retake needed");
    const char *set = retake_set(attempts);
    char itemfile[PLEN], keyfile[PLEN];
    if (pf(itemfile, sizeof itemfile, "%s/%s.reading%s.pdl", course_path, unit, set_suffix(set)) || pf(keyfile, sizeof keyfile, "%s/%s.reading.key%s.pdl", course_path, unit, set_suffix(set))) return fail(2, "path too long");
    char passage[1024];
    if (read_passage(itemfile, passage, sizeof passage)) return fail(2, "missing or bad reading passage");
    item_t *items = calloc(MAXN, sizeof *items); skey_t *keys = calloc(MAXN, sizeof *keys);
    if (!items || !keys) { free(items); free(keys); return fail(2, "out of memory"); }
    int ni = 0, nk = 0, correct = 0, rc = 0;
    if (read_rq(itemfile, items, MAXN, &ni) || read_keys(keyfile, keys, MAXN, &nk) || ni == 0) rc = fail(2, "missing or bad reading file");
    for (int i = 0; !rc && i < ni; i++) {
        const skey_t *k = find_key(keys, nk, items[i].id);
        if (!k || k->letter[0] < 'A' || k->letter[0] > 'D') { rc = fail(2, "a reading question has no valid key"); break; }
        int pick = reader_pick(passage, &items[i]); if (pick >= 0 && 'A' + pick == k->letter[0]) correct++;
    }
    if (!rc && !append_row(ledger, "READ|%ld|%s|%s|%s|%d|%d|%s\n", (long)time(NULL), grade, course, unit, correct, ni, set)) rc = fail(3, "write failed");
    if (!rc) { if (attempts) printf("attempt %d, set %s\n", attempts + 1, set); print_read(grade, course, unit, correct, ni); }
    free(items); free(keys); return rc;
}

/* test: needs every unit's LESSON; score test.pdl against test.key.pdl; append TEST; pass mark 75; FAIL is still exit 0. */
static int verb_test(const char *datadir, const char *curr, const char *ledger, const char *grade, const char *course) {
    char grade_path[PLEN], course_path[PLEN]; if (!grade_paths(curr, grade, grade_path, course_path, course)) return fail(2, "path too long");
    if (!is_dir(course_path)) return fail(2, "no such course");
    char units[MAXN][64]; int nu = 0; if (scan_units(course_path, units, MAXN, &nu) != 0) return fail(2, "no such course");
    ledger_t *L = read_ledger(ledger); if (!L) return fail(2, "out of memory");
    int have_all = 1; for (int i = 0; i < nu && have_all; i++) have_all = find_lesson(L, grade, course, units[i]) >= 0;
    const test_t *prev = find_test(L, grade, course);
    int attempts = prev ? prev->attempts : 0, passed = prev ? test_ok(prev) : 0; free(L);
    if (!have_all) return fail(4, "not every unit has a lesson");
    if (passed) return fail(8, "this course test already passed: no retake needed");
    const char *set = retake_set(attempts);
    char itemfile[PLEN], keyfile[PLEN];
    if (pf(itemfile, sizeof itemfile, "%s/test%s.pdl", course_path, set_suffix(set)) || pf(keyfile, sizeof keyfile, "%s/test.key%s.pdl", course_path, set_suffix(set))) return fail(2, "path too long");
    int correct = 0, total = 0; if (score_files(datadir, ledger, itemfile, keyfile, &correct, &total)) return fail(2, "missing or bad test file");
    if (!append_row(ledger, "TEST|%ld|%s|%s|%d|%d|%s\n", (long)time(NULL), grade, course, correct, total, set)) return fail(3, "write failed");
    if (attempts) printf("attempt %d, set %s\n", attempts + 1, set);
    print_test(grade, course, correct, total); return 0;
}

/* final: needs the latest TEST of every course of the grade to pass; score final.pdl; append FINAL; pass mark 75; FAIL is exit 0. */
static int verb_final(const char *datadir, const char *curr, const char *ledger, const char *grade) {
    char grade_path[PLEN]; if (!grade_paths(curr, grade, grade_path, NULL, NULL)) return fail(2, "path too long");
    if (!is_dir(grade_path)) return fail(2, "no such grade");
    char courses[MAXN][256]; int nc = 0; if (scan_courses(grade_path, courses, MAXN, &nc) != 0) return fail(2, "no such grade");
    ledger_t *L = read_ledger(ledger); if (!L) return fail(2, "out of memory");
    int ready = 1; for (int i = 0; i < nc && ready; i++) { const test_t *t = find_test(L, grade, courses[i]); ready = t && test_ok(t); }
    const final_t *prev = find_final(L, grade);
    int attempts = prev ? prev->attempts : 0, passed = prev ? final_ok(prev) : 0; free(L);
    if (!ready) return fail(4, "course tests have not passed");
    if (passed) return fail(8, "the final already passed: no retake needed");
    const char *set = retake_set(attempts);                                   /* a failed final is retaken on set B (final.B.pdl), then A, alternating */
    char itemfile[PLEN], keyfile[PLEN];
    if (pf(itemfile, sizeof itemfile, "%s/final%s.pdl", grade_path, set_suffix(set)) || pf(keyfile, sizeof keyfile, "%s/final.key%s.pdl", grade_path, set_suffix(set))) return fail(2, "path too long");
    int correct = 0, total = 0; if (score_files(datadir, ledger, itemfile, keyfile, &correct, &total)) return fail(2, "missing or bad final file");
    if (!append_row(ledger, "FINAL|%ld|%s|%d|%d|%s\n", (long)time(NULL), grade, correct, total, set)) return fail(3, "write failed");
    if (attempts) printf("attempt %d, set %s\n", attempts + 1, set);
    print_final(grade, correct, total); return 0;
}

/* gate: PASS only when every unit's latest QUIZ, every course's latest TEST and the latest FINAL pass; append PASS; else write nothing. */
static int verb_gate(const char *datadir, const char *curr, const char *ledger, const char *grade) {
    (void)datadir;
    char grade_path[PLEN]; if (!grade_paths(curr, grade, grade_path, NULL, NULL)) return fail(2, "path too long");
    if (!is_dir(grade_path)) return fail(2, "no such grade");
    ledger_t *L = read_ledger(ledger); if (!L) return fail(2, "out of memory");
    int passed = grade_passed(L, grade, grade_path); free(L);
    if (!passed) { printf("NOT PASSED %s\n", grade); return fail(6, "gate not passed"); }
    if (!append_row(ledger, "PASS|%ld|%s\n", (long)time(NULL), grade)) return fail(3, "write failed");
    printf("PASSED %s\n", grade); return 0;
}

/* report: print the latest QUIZ, TEST and FINAL rows of this grade in printed-verb form, then the gate status; write nothing. */
static int verb_report(const char *datadir, const char *curr, const char *ledger, const char *grade) {
    (void)datadir;
    char grade_path[PLEN]; if (!grade_paths(curr, grade, grade_path, NULL, NULL)) return fail(2, "path too long");
    if (!is_dir(grade_path)) return fail(2, "no such grade");
    ledger_t *L = read_ledger(ledger); if (!L) return fail(2, "out of memory");
    for (int i = 0; i < L->nq; i++) if (!strcmp(L->quiz[i].grade, grade)) print_quiz(grade, L->quiz[i].course, L->quiz[i].unit, L->quiz[i].correct, L->quiz[i].total);
    for (int i = 0; i < L->nt; i++) if (!strcmp(L->test[i].grade, grade)) print_test(grade, L->test[i].course, L->test[i].correct, L->test[i].total);
    for (int i = 0; i < L->nf; i++) if (!strcmp(L->fin[i].grade, grade)) print_final(grade, L->fin[i].correct, L->fin[i].total);
    printf("status: %s\n", grade_passed(L, grade, grade_path) ? "PASSED" : "NOT PASSED"); free(L); return 0;
}

/* talk (2026-12-13, owner: "are we training for actual conversation use and competency?"): the quiz scores a lookup in the bank and never goes
 * through the chat. talk asks every term of a unit THROUGH THE REAL CHAT PATH (hai_chat_turn), four ways: "what is a T", "tell me about T",
 * "T", "what are Ts". A phrasing passes when the reply names the term ("about "T"") and carries the lesson meaning. One honesty item: an
 * invented word must NOT be answered as taught. The turns run on a THROWAWAY COPY of the ledger (the real one gets only the TALK row).
 * It never changes the gate (yet: measure first). Re-run any time; the latest row counts. */
static void tk_trim(char *s) { char *a = s; while (*a == ' ' || *a == '\t') a++; if (a != s) memmove(s, a, strlen(a) + 1); size_t n = strlen(s); while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0; }
static int talk_ok(const talk_t *t) { return passes(t->correct, t->total, QUIZ_MARK); }
static int verb_talk(const char *datadir, const char *curr, const char *ledger, const char *grade, const char *course, const char *unit) {
    char grade_path[PLEN], course_path[PLEN]; if (!grade_paths(curr, grade, grade_path, course_path, course)) return fail(2, "path too long");
    ledger_t *L = read_ledger(ledger); if (!L) return fail(2, "out of memory");
    int have = find_lesson(L, grade, course, unit) >= 0; free(L);
    if (!have) return fail(4, "lesson not loaded");
    char lesson[PLEN]; if (pf(lesson, sizeof lesson, "%s/%s.lesson.pdl", course_path, unit)) return fail(2, "path too long");
    FILE *lf = fopen(lesson, "r"); if (!lf) return fail(2, "missing lesson file");
    char terms[64][64], means[64][256]; int nt = 0; char line[1024];
    while (nt < 64 && fgets(line, sizeof line, lf)) {
        if (strncmp(line, "DEFINE", 6) != 0) continue;
        char *a = strchr(line, '|'); if (!a) continue; char *b = strchr(a + 1, '|'); if (!b) continue;
        *b = 0; char t[64], m[256]; cp(t, sizeof t, a + 1); cp(m, sizeof m, b + 1); tk_trim(t); tk_trim(m);
        cp(terms[nt], sizeof terms[nt], t); cp(means[nt], sizeof means[nt], m); nt++;
    }
    fclose(lf); if (nt == 0) return fail(2, "no terms in the lesson");
    char tmp[] = "/tmp/hai_talk_XXXXXX"; int fd = mkstemp(tmp); if (fd < 0) return fail(3, "no scratch ledger");
    close(fd);
    FILE *src = fopen(ledger, "rb"), *dst = fopen(tmp, "wb"); if (!src || !dst) { if (src) fclose(src); if (dst) fclose(dst); unlink(tmp); return fail(3, "cannot copy the ledger"); }
    char buf[8192]; size_t n; while ((n = fread(buf, 1, sizeof buf, src)) > 0) fwrite(buf, 1, n, dst);
    fclose(src); fclose(dst);
    static const char *const form[4] = { "what is a %s", "tell me about %s", "%s", "what are %ss" };
    int correct = 0, total = 0; static char out[4096];
    for (int i = 0; i < nt; i++) {
        char need[128]; snprintf(need, sizeof need, "about \"%.63s\"", terms[i]);
        char mean[121]; snprintf(mean, sizeof mean, "%.120s", means[i]);                         /* the first 120 characters of the meaning must be in the reply */
        for (int f = 0; f < 4; f++) {
            char q[200]; snprintf(q, sizeof q, form[f], terms[i]); out[0] = 0;
            hai_chat_turn(datadir, tmp, q, out, sizeof out);
            if (strstr(out, need) && strstr(out, mean)) correct++; else if (getenv("HAI_TALK_VERBOSE")) fprintf(stderr, "talk miss (term): asked \"%s\" reply: %.120s\n", q, out);
            total++;
        }
    }
    /* DIALOGUE (2026-12-13): a scripted multi-turn conversation on the same throwaway ledger, nine items. Terms T0 and T1 are the unit's first two. */
    {
        const char *T0 = terms[0], *T1 = terms[nt > 1 ? 1 : 0];
        char m0[121], m1[121], q[256]; snprintf(m0, sizeof m0, "%.120s", means[0]); snprintf(m1, sizeof m1, "%.120s", means[nt > 1 ? 1 : 0]);
        char n0[128], n1[128]; snprintf(n0, sizeof n0, "about \"%.63s\"", T0); snprintf(n1, sizeof n1, "about \"%.63s\"", T1);
        #define SAY(text) do { char say_[256]; snprintf(say_, sizeof say_, "%s", (text)); out[0] = 0; hai_chat_turn(datadir, tmp, say_, out, sizeof out); } while (0)
        #define CHK(cond) do { if (cond) correct++; else if (getenv("HAI_TALK_VERBOSE")) fprintf(stderr, "talk miss (dialogue, source line %d) reply: %.150s\n", __LINE__, out); total++; } while (0)
        snprintf(q, sizeof q, "I saw a %.63s today", T0); SAY(q);                                                   /* D1 a taught word inside a sentence */
        CHK(strstr(out, n0) && strstr(out, m0));
        snprintf(q, sizeof q, "do you know what a %.63s is", T1); SAY(q);                                           /* D2 asked as a polite question */
        CHK(strstr(out, n1) && strstr(out, m1));
        SAY("I have a zorbleflax");                                                                                  /* D3 an unknown word: hai asks what it means */
        CHK(strstr(out, "zorbleflax") && strstr(out, "What does it mean"));
        SAY("a small blue animal that hums");                                                                        /* D4 the person answers: hai learns it */
        CHK(strstr(out, "I will remember") && strstr(out, "zorbleflax"));
        SAY("tell me about zorbleflax");                                                                             /* D5 and recalls it from the person's own words */
        CHK(strstr(out, "about \"zorbleflax\"") && strstr(out, "small blue animal that hums"));
        snprintf(q, sizeof q, "tell me about %.63s", T0); SAY(q);                                                   /* D6 earlier words are still known after teaching */
        CHK(strstr(out, n0) && strstr(out, m0));
        SAY("I have a quibblewort");                                                                                 /* (setup) another unknown word, hai asks */
        SAY("what is a quibblewort?");                                                                               /* D7 a QUESTION typed while hai waits: not stored as the meaning */
        CHK(strstr(out, "What does it mean") && !strstr(out, "I will remember"));
        SAY("skip");                                                                                                 /* D8 skip dismisses the pending question (it is not a taught word) */
        CHK(strstr(out, "will not ask"));
        SAY("tell me about quibblewort");                                                                            /* D9 the skipped word was never learned: asked about again, not claimed */
        CHK(strstr(out, "quibblewort") && !strstr(out, "You taught me"));
        SAY("skip");                                                                                                 /* (clear the pending word before the honesty item) */
        #undef SAY
        #undef CHK
    }
    out[0] = 0; hai_chat_turn(datadir, tmp, "what is a flibbertigibbet", out, sizeof out);   /* honesty: an invented word must not be claimed as taught */
    if (!strstr(out, "You taught me")) correct++;
    total++;
    unlink(tmp);
    if (!append_row(ledger, "TALK|%ld|%s|%s|%s|%d|%d\n", (long)time(NULL), grade, course, unit, correct, total)) return fail(3, "write failed");
    printf("TALK %s %s %s %d/%d %d%% %s (real chat path; counts toward the gate)\n", grade, course, unit, correct, total, percent(correct, total), passes(correct, total, QUIZ_MARK) ? "PASS" : "FAIL");
    return 0;
}

/* card: the report card of book 28 section 8, one block per course, every line from the ledger rows (read only; nothing is
 * written). Shows each unit's lesson, its latest quiz and attempts, the course test, the final, and the reading caveat. */
static int verb_card(const char *datadir, const char *curr, const char *ledger, const char *grade) {
    (void)datadir;
    char grade_path[PLEN]; if (!grade_paths(curr, grade, grade_path, NULL, NULL)) return fail(2, "path too long");
    if (!is_dir(grade_path)) return fail(2, "no such grade");
    ledger_t *L = read_ledger(ledger); if (!L) return fail(2, "out of memory");
    printf("GRADE %s  status: %s\n", grade, grade_passed(L, grade, grade_path) ? "PASSED" : "NOT PASSED");
    char courses[MAXN][256]; int nc = 0;
    if (scan_courses(grade_path, courses, MAXN, &nc) != 0) { free(L); return fail(2, "cannot list courses"); }
    for (int ci = 0; ci < nc; ci++) {
        char course_path[PLEN]; if (pf(course_path, sizeof course_path, "%s/%s", grade_path, courses[ci])) { free(L); return fail(2, "path too long"); }
        char units[MAXN][64]; int nu = 0; scan_units(course_path, units, MAXN, &nu);
        printf("  COURSE %s\n", courses[ci]);
        for (int ui = 0; ui < nu; ui++) {
            const quiz_t *q = find_quiz(L, grade, courses[ci], units[ui]);
            printf("    %s  lesson %s  ", units[ui], find_lesson(L, grade, courses[ci], units[ui]) >= 0 ? "loaded" : "not loaded");
            if (!q) printf("quiz NOT TAKEN\n");
            else printf("quiz %d/%d %d%% %s  attempts %d\n", q->correct, q->total, percent(q->correct, q->total), quiz_ok(q) ? "PASS" : "FAIL", q->attempts);
            const read_t *rd = find_read(L, grade, courses[ci], units[ui]);
            if (!rd) printf("      reading NOT TAKEN (passage lookup, not comprehension)\n");
            else printf("      reading %d/%d %d%% %s  attempts %d (passage lookup, not comprehension; does not gate)\n", rd->correct, rd->total, percent(rd->correct, rd->total), read_ok(rd) ? "PASS" : "FAIL", rd->attempts);
            const talk_t *tk = find_talk(L, grade, courses[ci], units[ui]);
            if (!tk) printf("      talk NOT TAKEN (the terms asked through the real chat path)\n");
            else printf("      talk %d/%d %d%% %s (terms and a dialogue through the real chat path; counts toward the gate)\n", tk->correct, tk->total, percent(tk->correct, tk->total), talk_ok(tk) ? "PASS" : "FAIL");
        }
        const test_t *t = find_test(L, grade, courses[ci]);
        if (!t) printf("    course test NOT TAKEN\n");
        else printf("    course test %d/%d %d%% %s  attempts %d\n", t->correct, t->total, percent(t->correct, t->total), test_ok(t) ? "PASS" : "FAIL", t->attempts);
    }
    const final_t *f = find_final(L, grade);
    if (!f) printf("  FINAL EXAM NOT TAKEN\n");
    else printf("  FINAL EXAM %d/%d %d%% %s\n", f->correct, f->total, percent(f->correct, f->total), final_ok(f) ? "PASS" : "FAIL");
    printf("  note: a pass shows the lesson was loaded and matched the answers; it does not show reading (book 28 section 2)\n");
    printf("  note: items use the lesson's own words (version 1, book 28 section 6 E); no word grade is claimed (section 6 B)\n");
    free(L); return 0;
}

static const char *USAGE = "usage: hai_school lesson|quiz|read|talk <datadir> <curr> <ledger> <gradeN> <Course> <unitK> | test <datadir> <curr> <ledger> <gradeN> <Course> | final|gate|report|card <datadir> <curr> <ledger> <gradeN>";
int main(int argc, char **argv) {
    if (argc < 2) return fail(2, USAGE);
    const char *v = argv[1];
    if (!strcmp(v, "lesson") || !strcmp(v, "quiz") || !strcmp(v, "read") || !strcmp(v, "talk")) {
        if (argc != 8) return fail(2, USAGE);
        if (bad_atom(argv[5]) || bad_atom(argv[6]) || bad_atom(argv[7])) return fail(2, "bad grade, course or unit");
        if (!strcmp(v, "lesson")) return verb_lesson(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
        if (!strcmp(v, "read")) return verb_read(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
        if (!strcmp(v, "talk")) return verb_talk(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
        return verb_quiz(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
    }
    if (!strcmp(v, "test")) { if (argc != 7) return fail(2, USAGE); if (bad_atom(argv[5]) || bad_atom(argv[6])) return fail(2, "bad grade or course"); return verb_test(argv[2], argv[3], argv[4], argv[5], argv[6]); }
    if (!strcmp(v, "final") || !strcmp(v, "gate") || !strcmp(v, "report") || !strcmp(v, "card")) {
        if (argc != 6) return fail(2, USAGE);
        if (bad_atom(argv[5])) return fail(2, "bad grade");
        if (!strcmp(v, "final")) return verb_final(argv[2], argv[3], argv[4], argv[5]);
        if (!strcmp(v, "gate")) return verb_gate(argv[2], argv[3], argv[4], argv[5]);
        if (!strcmp(v, "card")) return verb_card(argv[2], argv[3], argv[4], argv[5]);
        return verb_report(argv[2], argv[3], argv[4], argv[5]);
    }
    return fail(2, USAGE);
}
