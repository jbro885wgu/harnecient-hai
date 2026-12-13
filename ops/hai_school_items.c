/* hai_school_items: writes the quiz, test, final and reading items of a grade from its lesson files. NOT a model: a fixed rule, so the same
 * lessons always give the same items (2026-12-13; replaces the scratch scripts of 2026-12-11 that were lost).
 *
 *   hai_school_items <gradedir> <gradeLabel>        e.g. hai_school_items chat/curriculum/grade2-core grade2-core
 *
 * Input: <gradedir>/<Course>/unit1..3.lesson.pdl, each "DEFINE | term | meaning" (6 per unit, so 18 terms per course).
 * Output, per course: unitK.quiz.pdl + unitK.quiz.key.pdl (set A), unitK.quiz.B.pdl + unitK.quiz.key.B.pdl (set B), test.pdl/test.key.pdl, test.B.pdl/test.key.B.pdl,
 *   unitK.reading.pdl/.key.pdl and unitK.reading.B.pdl/.key.B.pdl; per grade: final.pdl/final.key.pdl and final.B.pdl/final.key.B.pdl.
 * Rule (same as grade 1): an item asks for a term's meaning; the three wrong options are the meanings of the terms at fixed OFFSETS later in the course list
 *   (wrapping at 18); the right one sits at letter index (term index mod 4), the wrong ones fill the other letters in order.
 *   offsets: quiz A +1 +2 +3, test A +4 +5 +6, final A +7 +8 +9 (terms 0 and 9 of each course), quiz B +10 +11 +12, test B +13 +14 +15,
 *   final B +16 +17 +5 (terms 4 and 13 of each course).
 * Reading (lookup, not comprehension): passage = "This passage is about T1, T2, and T3." from three terms of the unit; set A = unit terms 1-3, set B = 4-6;
 *   r1 asks for the first passage term (right option at letter B), r2 for the second (letter D); the wrong options are the other three unit terms.
 * Refuses (exit 3, writes nothing for that course) when a course has not exactly 18 terms, a term or meaning repeats in the course, or a meaning holds "|".
 * Exit: 0 ok, 2 usage / no such folder, 3 bad data. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

#define NT 18
#define PER 6
#define PL 4096
typedef struct { char name[64]; char term[NT][64]; char mean[NT][256]; } course_t;

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
    return s;
}
static int cmpstr(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

/* read the three lesson files of a course; 0 ok, else a message in *why */
static int load_course(const char *grade_dir, const char *name, course_t *c, const char **why) {
    memset(c, 0, sizeof *c); snprintf(c->name, sizeof c->name, "%s", name);
    int n = 0;
    for (int u = 1; u <= 3; u++) {
        char p[PL]; snprintf(p, sizeof p, "%s/%s/unit%d.lesson.pdl", grade_dir, name, u);
        FILE *f = fopen(p, "r"); if (!f) { *why = "a lesson file is missing"; return 3; }
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "DEFINE", 6) != 0) continue;
            char *a = strchr(line, '|'); if (!a) continue;
            char *b = strchr(a + 1, '|'); if (!b) continue;
            *b = 0; char *t = trim(a + 1); char *m = trim(b + 1);
            if (strchr(m, '|') || !*t || !*m) { fclose(f); *why = "an empty term or meaning, or a | in a meaning"; return 3; }
            if (n >= NT) { fclose(f); *why = "more than 18 terms"; return 3; }
            snprintf(c->term[n], sizeof c->term[n], "%s", t); snprintf(c->mean[n], sizeof c->mean[n], "%s", m); n++;
        }
        fclose(f);
    }
    if (n != NT) { *why = "not exactly 18 terms"; return 3; }
    for (int i = 0; i < NT; i++) for (int j = i + 1; j < NT; j++) {
        if (!strcmp(c->term[i], c->term[j])) { *why = "a term repeats"; return 3; }
        if (!strcmp(c->mean[i], c->mean[j])) { *why = "a meaning repeats"; return 3; }
    }
    return 0;
}

/* one meaning item: right option at letter (idx mod 4), wrong ones from the offsets in order */
static void meaning_item(FILE *fi, FILE *fk, const char *id, const course_t *c, int idx, const int off[3]) {
    const char *opt[4] = { 0, 0, 0, 0 }; int pos = idx % 4, d = 0;
    for (int k = 0; k < 4; k++) opt[k] = (k == pos) ? c->mean[idx] : c->mean[(idx + off[d++]) % NT];
    fprintf(fi, "ITEM | %s | %s | %s | %s | %s | %s\n", id, c->term[idx], opt[0], opt[1], opt[2], opt[3]);
    fprintf(fk, "KEY | %s | %c\n", id, "ABCD"[pos]);
}

static FILE *open_w(const char *dir, const char *course, const char *file) {
    char p[PL]; if (course) snprintf(p, sizeof p, "%s/%s/%s", dir, course, file); else snprintf(p, sizeof p, "%s/%s", dir, file);
    return fopen(p, "w");
}

/* a reading unit: passage from unit terms base+pb..pb+2; wrong options are the other three unit terms */
static int reading_unit(const char *dir, const char *grade, const course_t *c, int unit, int setB) {
    int base = (unit - 1) * PER, pb = setB ? 3 : 0, ob = setB ? 0 : 3;
    char fn[64], kn[64];
    snprintf(fn, sizeof fn, "unit%d.reading%s.pdl", unit, setB ? ".B" : ""); snprintf(kn, sizeof kn, "unit%d.reading.key%s.pdl", unit, setB ? ".B" : "");
    FILE *fi = open_w(dir, c->name, fn), *fk = open_w(dir, c->name, kn); if (!fi || !fk) return 3;
    /* the first triple (in index order) of the unit's 6 terms where no term of the other triple contains or is contained by a chosen term;
     * set A takes it, set B the other three (the condition is symmetric). Needed because "color" and "primary color" are one word apart. */
    int selA[3] = { -1, -1, -1 }, othA[3] = { 0, 0, 0 };
    for (int i = 0; i < PER && selA[0] < 0; i++) for (int j = i + 1; j < PER && selA[0] < 0; j++) for (int k = j + 1; k < PER && selA[0] < 0; k++) {
        int in[PER] = { 0 }; in[i] = in[j] = in[k] = 1; int o[3], no = 0; for (int t = 0; t < PER; t++) if (!in[t]) o[no++] = t;
        int ok = 1; const int s[3] = { i, j, k };
        for (int a = 0; a < 3 && ok; a++) for (int b = 0; b < 3 && ok; b++)
            if (strstr(c->term[base + s[a]], c->term[base + o[b]]) || strstr(c->term[base + o[b]], c->term[base + s[a]])) ok = 0;
        if (ok) { for (int t = 0; t < 3; t++) { selA[t] = s[t]; othA[t] = o[t]; } }
    }
    if (selA[0] < 0) return 4;
    const int *sel = setB ? othA : selA, *oth = setB ? selA : othA;
    (void)pb; (void)ob;
    char passage[512]; snprintf(passage, sizeof passage, "This passage is about %s, %s, and %s. Read it and see the words in it.", c->term[base + sel[0]], c->term[base + sel[1]], c->term[base + sel[2]]);
    fprintf(fi, "# %s %s unit %d reading (passage LOOKUP, not comprehension). GENERATED by hai_school_items (not a model): set %c.\n", grade, c->name, unit, setB ? 'B' : 'A');
    fprintf(fk, "# %s %s unit %d reading key, set %c. Never read by the chat.\n", grade, c->name, unit, setB ? 'B' : 'A');
    fprintf(fi, "PASSAGE | p1 | %s\n", passage);
    int bad = 0;
    for (int q = 0; q < 2; q++) {
        int pos = (q == 0 ? 1 : 3) - (setB ? 1 : 0), d = 0; const char *opt[4];      /* set A: letters B and D; set B: A and C (as the grade 1 files) */
        for (int k = 0; k < 4; k++) opt[k] = (k == pos) ? c->term[base + sel[q]] : c->term[base + oth[d++]];
        for (int k = 0; k < 4; k++) if (k != pos && strstr(passage, opt[k])) bad = 1;      /* a wrong option must not occur inside the passage text */
        fprintf(fi, "RQ | r%d | Which of these words is in the passage? | %s | %s | %s | %s\n", q + 1, opt[0], opt[1], opt[2], opt[3]);
        fprintf(fk, "KEY | r%d | %c\n", q + 1, "ABCD"[pos]);
    }
    fclose(fi); fclose(fk);
    return bad ? 4 : 0;
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: hai_school_items <gradedir> <gradeLabel>\n"); return 2; }
    const char *dir = argv[1], *grade = argv[2];
    DIR *d = opendir(dir); if (!d) { fprintf(stderr, "hai_school_items: no such folder: %s\n", dir); return 2; }
    char names[32][64]; int nn = 0; struct dirent *e;
    while ((e = readdir(d)) && nn < 32) {
        if (e->d_name[0] == '.' || strlen(e->d_name) > 63) continue;
        char p[PL]; snprintf(p, sizeof p, "%s/%s/unit1.lesson.pdl", dir, e->d_name);
        struct stat st; if (stat(p, &st) == 0) snprintf(names[nn++], 64, "%.63s", e->d_name);
    }
    closedir(d);
    if (nn == 0) { fprintf(stderr, "hai_school_items: no course with unit1.lesson.pdl in %s\n", dir); return 2; }
    qsort(names, (size_t)nn, 64, cmpstr);
    static course_t cs[32]; int rc = 0;
    for (int i = 0; i < nn; i++) { const char *why = ""; if (load_course(dir, names[i], &cs[i], &why)) { fprintf(stderr, "hai_school_items: %s: %s\n", names[i], why); rc = 3; } }
    if (rc) return rc;
    static const int qa[3] = { 1, 2, 3 }, ta[3] = { 4, 5, 6 }, fa[3] = { 7, 8, 9 }, qb[3] = { 10, 11, 12 }, tb[3] = { 13, 14, 15 }, fb[3] = { 16, 17, 5 };
    for (int i = 0; i < nn; i++) {
        const course_t *c = &cs[i];
        for (int set = 0; set < 2; set++) {                                   /* unit quizzes */
            for (int u = 1; u <= 3; u++) {
                char fn[64], kn[64], id[32];
                snprintf(fn, sizeof fn, "unit%d.quiz%s.pdl", u, set ? ".B" : ""); snprintf(kn, sizeof kn, "unit%d.quiz.key%s.pdl", u, set ? ".B" : "");
                FILE *fi = open_w(dir, c->name, fn), *fk = open_w(dir, c->name, kn); if (!fi || !fk) { fprintf(stderr, "hai_school_items: cannot write %s\n", c->name); return 3; }
                fprintf(fi, "# %s %s unit %d quiz%s. GENERATED by hai_school_items (not a model): same-course distractors at course offsets %s; correct letter at term index mod 4.\n", grade, c->name, u, set ? ", SET B (retake)" : "", set ? "+10 +11 +12" : "+1 +2 +3");
                fprintf(fk, "# %s %s unit %d quiz key%s. Never read by the chat.\n", grade, c->name, u, set ? ", set B" : "");
                for (int t = 0; t < PER; t++) { snprintf(id, sizeof id, "u%d%c%d", u, set ? 'b' : 'q', t + 1); meaning_item(fi, fk, id, c, (u - 1) * PER + t, set ? qb : qa); }
                fclose(fi); fclose(fk);
                int r = reading_unit(dir, grade, c, u, set); if (r) { fprintf(stderr, "hai_school_items: %s unit %d reading: %s\n", c->name, u, r == 4 ? "a wrong option appears in the passage text" : "cannot write"); rc = 3; }
            }
            FILE *fi = open_w(dir, c->name, set ? "test.B.pdl" : "test.pdl"), *fk = open_w(dir, c->name, set ? "test.key.B.pdl" : "test.key.pdl");   /* course test */
            if (!fi || !fk) return 3;
            fprintf(fi, "# %s %s course test%s (18 items, all terms). GENERATED by hai_school_items: distractors at course offsets %s.\n", grade, c->name, set ? ", SET B (retake)" : "", set ? "+13 +14 +15" : "+4 +5 +6");
            fprintf(fk, "# %s %s course test key%s. Never read by the chat.\n", grade, c->name, set ? ", set B" : "");
            for (int t = 0; t < NT; t++) { char id[32]; snprintf(id, sizeof id, "t%s%d", set ? "b" : "", t + 1); meaning_item(fi, fk, id, c, t, set ? tb : ta); }
            fclose(fi); fclose(fk);
        }
    }
    for (int set = 0; set < 2; set++) {                                       /* the final: two terms per course */
        FILE *fi = open_w(dir, NULL, set ? "final.B.pdl" : "final.pdl"), *fk = open_w(dir, NULL, set ? "final.key.B.pdl" : "final.key.pdl"); if (!fi || !fk) return 3;
        fprintf(fi, "# %s final exam%s (cumulative, %d items: two terms from each course). GENERATED by hai_school_items: distractors at course offsets %s.\n", grade, set ? ", SET B (retake)" : "", nn * 2, set ? "+16 +17 +5" : "+7 +8 +9");
        fprintf(fk, "# %s final exam key%s. Never read by the chat.\n", grade, set ? ", set B" : "");
        for (int i = 0; i < nn; i++) for (int k = 0; k < 2; k++) {
            char id[160]; snprintf(id, sizeof id, "f%.63s-%d", cs[i].name, k + 1);
            if (set) snprintf(id, sizeof id, "f%.63sb-%d", cs[i].name, k + 1);
            meaning_item(fi, fk, id, &cs[i], set ? (k ? 13 : 4) : (k ? 9 : 0), set ? fb : fa);
        }
        fclose(fi); fclose(fk);
    }
    printf("hai_school_items: %s: %d courses, items written (quiz, test, reading and final, sets A and B)\n", grade, nn);
    return rc;
}
