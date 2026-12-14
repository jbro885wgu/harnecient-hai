/* hai_chat_core.c - see hai_chat_core.h.
 * Rows are split keeping EMPTY fields (strtok drops them and shifts columns).
 * Learning: a grade adds reward/punish from RULE rows (grade_<g>_reward / grade_<g>_punish) into the
 * GRADE row itself, so the ledger alone decides the weights (rules changing later do not rewrite history).
 * Use of weights: (1) the concept with the most matched words wins, and ties go to the HIGHER weight,
 * then to file order; (2) the fallback options are listed by concept weight, highest first.
 * Replies are never rewritten by learning: weights only choose among what was written. */
#define _GNU_SOURCE
#include <stdio.h>
#include <strings.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <dirent.h>   /* /act: the allow-list is a folder of data files; reading it is the ONLY thing this file does with the outside (no process is ever started) */
#include "hai_chat_core.h"

#define MAXC 64
#define MAXW 16
#define LINE 2048
#define MAXL 256
#define TMAX HAI_TAUGHT_MAX   /* the engine table size; the number lives in hai_chat_core.h */

typedef struct { char id[64], words[MAXW][64]; int nw; char reply[64], label[64]; } concept_t;
typedef struct { char from[32], concept[64], to[32], action[32]; } next_t;
typedef struct { char id[64], text[512]; } reply_t;
typedef struct { char id[64]; double r, p; } count_t;

/* Split a '|' row in place, keeping empty fields; trims spaces and the line end. */
static int split_keep(char *line, char **f, int max) {
    int n = 0; char *p = line;
    if (max <= 0) return 0;
    f[n++] = p;
    while (*p && n < max) {
        if (*p == '|') { *p = 0; f[n++] = p + 1; }
        p++;
    }
    for (int i = 0; i < n; i++) {
        char *s = f[i]; while (*s == ' ') s++; f[i] = s;
        char *e = f[i] + strlen(f[i]);
        while (e > f[i] && (e[-1] == ' ' || e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
    }
    return n;
}

static int rule_found = 0;
static long rule_long(const char *dir, const char *key, long dflt) {
    char path[1024], line[LINE];
    snprintf(path, sizeof path, "%s/chat_rules.pdl", dir);
    FILE *f = fopen(path, "r");
    rule_found = 0;
    if (!f) return dflt;
    while (fgets(line, sizeof line, f)) {
        char k[128]; long v;
        if (sscanf(line, "RULE | %127[^|] | %ld", k, &v) == 2) {
            for (char *p = k; *p; p++) if (*p == ' ') { *p = 0; break; }
            if (strcmp(k, key) == 0) { fclose(f); rule_found = 1; return v; }
        }
    }
    fclose(f);
    return dflt;
}

static int load_concepts(const char *dir, concept_t *cs, int max) {
    char path[1024], line[LINE]; int n = 0;
    snprintf(path, sizeof path, "%s/concepts.pdl", dir);
    FILE *f = fopen(path, "r"); if (!f) return -1;
    while (fgets(line, sizeof line, f) && n < max) {
        if (line[0] == '#' || strncmp(line, "CONCEPT", 7) != 0) continue;
        char *fld[5]; int nf = split_keep(line, fld, 5);
        if (nf < 5) continue;
        concept_t *c = &cs[n];
        snprintf(c->id, sizeof c->id, "%s", fld[1]);
        c->nw = 0;
        char words[LINE]; snprintf(words, sizeof words, "%s", fld[2]);
        char *ws = NULL;
        for (char *w = strtok_r(words, ",", &ws); w && c->nw < MAXW; w = strtok_r(NULL, ",", &ws)) {
            while (*w == ' ') w++;
            snprintf(c->words[c->nw++], 64, "%s", w);
        }
        snprintf(c->reply, sizeof c->reply, "%s", fld[3]);
        snprintf(c->label, sizeof c->label, "%s", fld[4]);
        n++;
    }
    fclose(f);
    return n;
}

static int load_replies(const char *dir, reply_t *rs, int max) {
    char path[1024], line[LINE]; int n = 0;
    snprintf(path, sizeof path, "%s/replies.pdl", dir);
    FILE *f = fopen(path, "r"); if (!f) return -1;
    while (fgets(line, sizeof line, f) && n < max) {
        if (line[0] == '#' || strncmp(line, "REPLY", 5) != 0) continue;
        char *fld[3]; int nf = split_keep(line, fld, 3);
        if (nf < 3) continue;
        snprintf(rs[n].id, sizeof rs[n].id, "%s", fld[1]);
        snprintf(rs[n].text, sizeof rs[n].text, "%s", fld[2]);
        n++;
    }
    fclose(f);
    return n;
}

static int load_next(const char *dir, next_t *ns, int max) {
    char path[1024], line[LINE]; int n = 0;
    snprintf(path, sizeof path, "%s/states.pdl", dir);
    FILE *f = fopen(path, "r"); if (!f) return -1;
    while (fgets(line, sizeof line, f) && n < max) {
        if (line[0] == '#' || strncmp(line, "NEXT", 4) != 0) continue;
        char *fld[5]; int nf = split_keep(line, fld, 5);
        if (nf < 5) continue;
        snprintf(ns[n].from, sizeof ns[n].from, "%s", fld[1]);
        snprintf(ns[n].concept, sizeof ns[n].concept, "%s", fld[2]);
        snprintf(ns[n].to, sizeof ns[n].to, "%s", fld[3]);
        snprintf(ns[n].action, sizeof ns[n].action, "%s", fld[4]);
        n++;
    }
    fclose(f);
    return n;
}

/* The /act allow-list (D221 plan, hai book 22 section 5): DATA only. Every `<datadir>/actions/<name>.pdl` row `ACTION|id|words|command template|slots|writes|needs` names an action hai may PROPOSE.
 * act_lookup finds one id (copying its command template into cmd) and, when `list` is given, collects up to `listcap` ids for a refusal message. Returns 1 when the id exists. Reads files only: this
 * program never starts a process and never will for /act (a case greps this file for process-spawning calls). The command column must not contain a bar (write / instead). */
static int act_lookup(const char *datadir, const char *id, char *cmd, size_t cap, char *list, size_t listcap) {
    char dir[1100], path[1400], line[LINE]; int found = 0; size_t off = 0;
    if (cmd && cap) cmd[0] = 0;
    if (list && listcap) list[0] = 0;
    snprintf(dir, sizeof dir, "%s/actions", datadir);
    DIR *d = opendir(dir); if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t n = strlen(e->d_name); if (n < 5 || strcmp(e->d_name + n - 4, ".pdl") != 0) continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        FILE *f = fopen(path, "r"); if (!f) continue;
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "ACTION|", 7) != 0) continue;
            char *fld[8]; int nf = split_keep(line, fld, 8); if (nf < 4) continue;
            if (list && off + 100 < listcap) off += (size_t)snprintf(list + off, listcap - off, "%s%s", off ? ", " : "", fld[1]);
            if (id && strcmp(fld[1], id) == 0 && !found) { if (cmd && cap) snprintf(cmd, cap, "%s", fld[3]); found = 1; }
        }
        fclose(f);
    }
    closedir(d);
    return found;
}

/* Everything the ledger says, replayed in one pass. */
typedef struct {
    char state[32], name[64];
    int turns, grades_today;
    char last_concept[64], last_reply[64];
    int last_graded_turn;
    count_t concepts[MAXC]; int nconcepts;
    count_t replies[MAXC];  int nreplies;
    char pending[64];                                   /* the word hai asked about and is waiting to hear the meaning of */
    struct { char word[64]; char meaning[200]; } taught[TMAX]; int ntaught;
    char marked[TMAX][64]; int nmarked;                  /* words marked "high" attention */
    struct { char word[64], concept[64]; } alias[TMAX]; int nalias;   /* ALIAS rows: a new word that triggers a built-in concept */
    struct { char word[64], text[200]; } say[TMAX]; int nsay;         /* SAY rows: the person's own answer for a word */
    struct { char word[64], id[96]; } act[TMAX]; int nact;            /* ACT rows: a word the person bound to an allow-listed action id (hai only PROPOSES its command) */
    char prop_verb[16], prop_path[256], prop_text[1536];            /* TOOLPROP row: a write or replace hai proposed and is waiting for the person to confirm */
    struct { char name[48]; char steps[1024]; } plan[32]; int nplan;   /* PLANDEF rows: a named chain of tool phrases joined by " then " (book/30 section 9) */
} ledger_t;

static count_t *count_for(count_t *arr, int *n, int max, const char *id) {
    for (int i = 0; i < *n; i++) if (strcmp(arr[i].id, id) == 0) return &arr[i];
    if (*n >= max) return NULL;
    snprintf(arr[*n].id, sizeof arr[*n].id, "%s", id);
    arr[*n].r = 0; arr[*n].p = 0;
    return &arr[(*n)++];
}

/* Seeds: hand-set starting counts per concept (chat/data/seeds.pdl, rows "SEED | concept | reward | punish").
 * They are counts like any other, applied before the ledger, so they show in the weights and in stats.
 * A seed for a concept that does not exist is refused (returns -1), never ignored. No seeds file = no seeds. */
static int apply_seeds(const char *dir, ledger_t *L) {
    char path[1024], line[LINE];
    snprintf(path, sizeof path, "%s/seeds.pdl", dir);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    static concept_t cs[MAXC];
    int nc = load_concepts(dir, cs, MAXC);
    if (nc < 0) { fclose(f); return -1; }
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || strncmp(line, "SEED", 4) != 0) continue;
        char *fld[4]; int nf = split_keep(line, fld, 4);
        if (nf != 4) continue;
        int known = 0;
        for (int i = 0; i < nc; i++) if (strcmp(cs[i].id, fld[1]) == 0) known = 1;
        if (!known) { fclose(f); return -1; }
        count_t *c = count_for(L->concepts, &L->nconcepts, MAXC, fld[1]);
        if (c) { c->r = atof(fld[2]); c->p = atof(fld[3]); }
    }
    fclose(f);
    return 0;
}

static void l_define(ledger_t *L, const char *word, const char *meaning) {
    int k = -1; for (int i = 0; i < L->ntaught; i++) if (strcmp(L->taught[i].word, word) == 0) k = i;
    if (k < 0 && L->ntaught < TMAX) k = L->ntaught++;
    if (k >= 0) { snprintf(L->taught[k].word, sizeof L->taught[k].word, "%s", word); snprintf(L->taught[k].meaning, sizeof L->taught[k].meaning, "%s", meaning); }
}
static void l_forget(ledger_t *L, const char *word) {
    for (int i = 0; i < L->ntaught; i++) if (strcmp(L->taught[i].word, word) == 0) { L->taught[i] = L->taught[--L->ntaught]; break; }
    for (int i = 0; i < L->nalias; i++) if (strcmp(L->alias[i].word, word) == 0) { L->alias[i] = L->alias[--L->nalias]; break; }
    for (int i = 0; i < L->nsay; i++) if (strcmp(L->say[i].word, word) == 0) { L->say[i] = L->say[--L->nsay]; break; }
    for (int i = 0; i < L->nact; i++) if (strcmp(L->act[i].word, word) == 0) { L->act[i] = L->act[--L->nact]; break; }
    for (int i = 0; i < L->nmarked; i++) if (strcmp(L->marked[i], word) == 0) { snprintf(L->marked[i], 64, "%s", L->marked[--L->nmarked]); break; }
}

/* One ledger line applied to the replayed state (replay() calls it per line; the viz verb calls it to look at the state after each turn). */
static void replay_line(ledger_t *L, char *line, long today) {
        if (strncmp(line, "TURN|", 5) == 0) {
            char *fld[9]; int nf = split_keep(line, fld, 9);
            if (nf < 8) return;
            L->turns++;
            snprintf(L->state, sizeof L->state, "%s", fld[5]);
            snprintf(L->last_concept, sizeof L->last_concept, "%s", fld[3]);
            snprintf(L->last_reply, sizeof L->last_reply, "%s", fld[4]);
            if (strcmp(fld[6], "store_name") == 0) snprintf(L->name, sizeof L->name, "%s", fld[7]);
            /* the teach loop: ask_word leaves a word pending; store_meaning turns the typed line into that word's meaning */
            if (strcmp(fld[6], "ask_word") == 0) snprintf(L->pending, sizeof L->pending, "%s", fld[7]); else L->pending[0] = 0;
            if (strcmp(fld[6], "store_meaning") == 0 && fld[7][0]) l_define(L, fld[7], fld[2]);
        } else if (strncmp(line, "PLANDEF|", 8) == 0) {
            char *fld[6]; int nf = split_keep(line, fld, 6);           /* PLANDEF|unix|name|steps|origin */
            if (nf >= 4) {
                int k = -1; for (int i = 0; i < L->nplan; i++) if (strcmp(L->plan[i].name, fld[2]) == 0) k = i;
                if (k < 0 && L->nplan < 32) k = L->nplan++;
                if (k >= 0) { snprintf(L->plan[k].name, sizeof L->plan[k].name, "%.47s", fld[2]); snprintf(L->plan[k].steps, sizeof L->plan[k].steps, "%.1023s", fld[3]); }
            }
        } else if (strncmp(line, "PLANDEL|", 8) == 0) {
            char *fld[4]; int nf = split_keep(line, fld, 4);           /* PLANDEL|unix|name */
            if (nf >= 3) for (int i = 0; i < L->nplan; i++) if (strcmp(L->plan[i].name, fld[2]) == 0) { L->plan[i] = L->plan[--L->nplan]; break; }
        } else if (strncmp(line, "TOOLPROP|", 9) == 0) {
            char *fld[6]; int nf = split_keep(line, fld, 6);           /* TOOLPROP|unix|verb|path|text */
            if (nf >= 5) { snprintf(L->prop_verb, sizeof L->prop_verb, "%.15s", fld[2]); snprintf(L->prop_path, sizeof L->prop_path, "%.255s", fld[3]); snprintf(L->prop_text, sizeof L->prop_text, "%.1535s", fld[4]); }
        } else if (strncmp(line, "DEFINE|", 7) == 0) {
            char *fld[6]; int nf = split_keep(line, fld, 6);           /* DEFINE|unix|word|meaning|origin */
            if (nf >= 4) l_define(L, fld[2], fld[3]);
        } else if (strncmp(line, "ALIAS|", 6) == 0) {
            char *fld[6]; int nf = split_keep(line, fld, 6);           /* ALIAS|unix|word|concept|origin */
            if (nf >= 4) {
                int k = -1; for (int i = 0; i < L->nalias; i++) if (strcmp(L->alias[i].word, fld[2]) == 0) k = i;
                if (k < 0 && L->nalias < TMAX) k = L->nalias++;
                if (k >= 0) { snprintf(L->alias[k].word, 64, "%s", fld[2]); snprintf(L->alias[k].concept, 64, "%s", fld[3]); }
            }
        } else if (strncmp(line, "SAY|", 4) == 0) {
            char *fld[6]; int nf = split_keep(line, fld, 6);           /* SAY|unix|word|text|origin */
            if (nf >= 4) {
                int k = -1; for (int i = 0; i < L->nsay; i++) if (strcmp(L->say[i].word, fld[2]) == 0) k = i;
                if (k < 0 && L->nsay < TMAX) k = L->nsay++;
                if (k >= 0) { snprintf(L->say[k].word, 64, "%s", fld[2]); snprintf(L->say[k].text, 200, "%s", fld[3]); }
                int known = 0; for (int i = 0; i < L->ntaught; i++) if (strcmp(L->taught[i].word, fld[2]) == 0) known = 1;
                if (!known) l_define(L, fld[2], "");                   /* a word with only an answer is still a word hai recognises */
            }
        } else if (strncmp(line, "ACT|", 4) == 0) {
            char *fld[6]; int nf = split_keep(line, fld, 6);           /* ACT|unix|word|action id|origin */
            if (nf >= 4) {
                int k = -1; for (int i = 0; i < L->nact; i++) if (strcmp(L->act[i].word, fld[2]) == 0) k = i;
                if (k < 0 && L->nact < TMAX) k = L->nact++;
                if (k >= 0) { snprintf(L->act[k].word, 64, "%s", fld[2]); snprintf(L->act[k].id, 96, "%s", fld[3]); }
            }
        } else if (strncmp(line, "FORGET|", 7) == 0) {
            char *fld[4]; int nf = split_keep(line, fld, 4);           /* FORGET|unix|word */
            if (nf >= 3) l_forget(L, fld[2]);
        } else if (strncmp(line, "MARK|", 5) == 0) {
            char *fld[5]; int nf = split_keep(line, fld, 5);          /* MARK|unix|word|level */
            if (nf < 4) return;
            int k = -1; for (int i = 0; i < L->nmarked; i++) if (strcmp(L->marked[i], fld[2]) == 0) k = i;
            if (strcmp(fld[3], "high") == 0) { if (k < 0 && L->nmarked < TMAX) snprintf(L->marked[L->nmarked++], 64, "%s", fld[2]); }
            else if (k >= 0) { for (int i = k; i + 1 < L->nmarked; i++) snprintf(L->marked[i], 64, "%s", L->marked[i + 1]); L->nmarked--; }
        } else if (strncmp(line, "GRADE|", 6) == 0) {
            char *fld[9]; int nf = split_keep(line, fld, 9);
            if (nf < 9) return;
            long day = atol(fld[8]);
            if (day == today) L->grades_today++;
            L->last_graded_turn = atoi(fld[2]);
            double rw = atof(fld[6]), pu = atof(fld[7]);
            count_t *c = count_for(L->concepts, &L->nconcepts, MAXC, fld[3]);
            if (c) { c->r += rw; c->p += pu; }
            count_t *r = count_for(L->replies, &L->nreplies, MAXC, fld[4]);
            if (r) { r->r += rw; r->p += pu; }
        }
}

static int replay(const char *ledger, long today, ledger_t *L, const char *datadir) {
    memset(L, 0, sizeof *L);
    snprintf(L->state, sizeof L->state, "start");
    L->last_graded_turn = -1;
    if (datadir && apply_seeds(datadir, L) != 0) return -1;
    FILE *f = fopen(ledger, "r"); if (!f) return 0;
    char line[LINE];
    while (fgets(line, sizeof line, f)) replay_line(L, line, today);
    fclose(f);
    return 0;
}

static double weight_of(const count_t *arr, int n, const char *id) {
    for (int i = 0; i < n; i++) if (strcmp(arr[i].id, id) == 0)
        return (arr[i].r + 1.0) / (arr[i].r + arr[i].p + 2.0);
    return 0.5;
}

/* Lowercase alphanumeric tokens. Returns the token count. */
static int tokens(const char *in, char toks[][64], int max) {
    int n = 0, k = 0; char cur[64];
    for (const char *p = in; ; p++) {
        if (*p && isalnum((unsigned char)*p)) { if (k < 63) cur[k++] = (char)tolower((unsigned char)*p); }
        else {
            if (k > 0 && n < max) { cur[k] = 0; snprintf(toks[n++], 64, "%s", cur); }
            k = 0;
            if (!*p) break;
        }
    }
    return n;
}

/* Replace every {key} in text with val. */
static void fill(char *text, size_t cap, const char *key, const char *val) {
    char pat[80]; snprintf(pat, sizeof pat, "{%s}", key);
    char *p = strstr(text, pat);
    while (p) {
        char tmp[1100]; size_t pre = (size_t)(p - text);
        snprintf(tmp, sizeof tmp, "%.*s%s%s", (int)pre, text, val, p + strlen(pat));
        snprintf(text, cap, "%.*s", (int)cap - 1, tmp);
        p = strstr(text + pre + strlen(val), pat);
    }
}
/* A line typed while hai waits for a meaning is a QUESTION (not a meaning) when it ends in "?" or starts with a
 * question or auxiliary word. Such a line is never stored as the meaning (2026-12-13, the bug in hai_train_validate). */
static int looks_like_question(const char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    if (n > 0 && s[n - 1] == '?') return 1;
    static const char *const qw[] = { "what", "who", "whom", "whose", "which", "where", "when", "why", "how",
                                      "is", "are", "am", "was", "were", "do", "does", "did", "can", "could",
                                      "would", "should", "will", NULL };
    char first[32]; size_t k = 0;
    while (s[k] == ' ' || s[k] == '\t') k++;
    while (s[k] && s[k] != ' ' && s[k] != '\t' && s[k] != '?' && k < 31) { first[k] = (char)tolower((unsigned char)s[k]); k++; }
    first[k] = 0;
    for (int i = 0; qw[i]; i++) if (strcmp(first, qw[i]) == 0) return 1;
    return 0;
}
/* How many sentence tokens a taught word covers starting at token t (0 = no match). A taught word of two words ("primary color") needs both
 * tokens in order. A token may also be the taught word plus "s" or "es" (reported through *exact = 0) ("plants" for "plant"). 2026-12-13: before this, a two-word
 * term could never match as itself (only its last word did) and a plural was an unknown word. */
static int taught_span(char toks[][64], int nt, int t, const char *word, int *exact) {
    char w[64]; snprintf(w, sizeof w, "%s", word);
    int n = 0; char *save = NULL; *exact = 1;
    for (char *p = strtok_r(w, " ", &save); p; p = strtok_r(NULL, " ", &save)) {
        if (t + n >= nt) return 0;
        const char *tk = toks[t + n]; size_t pl = strlen(p);
        if (strcmp(tk, p) != 0) {
            if (!(strncmp(tk, p, pl) == 0 && (strcmp(tk + pl, "s") == 0 || strcmp(tk + pl, "es") == 0))) return 0;
            *exact = 0;
        }
        n++;
    }
    return n;
}
static int is_stop(const char *dir, const char *w) {
    char path[1024], line[LINE]; snprintf(path, sizeof path, "%s/stopwords.pdl", dir);
    FILE *f = fopen(path, "r"); if (!f) return 0; int hit = 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "STOP", 4) != 0) continue;
        char *fld[3]; int nf = split_keep(line, fld, 3);
        if (nf >= 2 && strcmp(fld[1], w) == 0) { hit = 1; break; }
    }
    fclose(f); return hit;
}

/* 2026-12-13 conversation fixes (found by the status deck: the talk check only measured recall, open turns went wrong).
 * first_person: a reply that starts with I / my / me / we is a statement about the PERSON, not what a word means ("my name is Sam" was stored as the meaning of "today").
 * reasoning_question: a why / how / when / where / who / which / can-you question that is NOT a request for a definition (no explain, what, tell, mean, define, describe, about):
 *   hai can only say what words mean, so it must say so instead of quoting a word it happened to match ("why do plants need water" answered about "need"). */
static int first_person(const char *tok) {
    static const char *const fp[] = { "my", "i", "im", "me", "we", "mine", NULL };
    for (int i = 0; fp[i]; i++) if (strcmp(tok, fp[i]) == 0) return 1;
    return 0;
}
static int reasoning_question(char toks[][64], int nt) {
    static const char *const lead[] = { "why", "how", "when", "where", "who", "which", "can", "could", "would", "should", NULL };
    static const char *const defn[] = { "explain", "what", "whats", "tell", "mean", "means", "meaning", "define", "describe", "about", NULL };
    int is_lead = 0;
    for (int i = 0; lead[i] && nt > 0; i++) if (strcmp(toks[0], lead[i]) == 0) is_lead = 1;
    if (!is_lead) return 0;
    for (int t = 0; t < nt; t++) for (int i = 0; defn[i]; i++) if (strcmp(toks[t], defn[i]) == 0) return 0;
    return 1;
}
/* TOOL calc (a PURE function: no process is run, nothing is written; hai still never executes a command from chat). Two whole numbers (up to 9 digits) and an operator, as a word
 * (add plus, minus subtract, times multiply, divide divided) or a symbol between the numbers (3+4, 7*8, 9/3, 10-2). Returns 1 and the answer sentence in out, else 0. */
static int hai_calc(const char *clean, char toks[][64], int nt, char *out, size_t n) {
    long long v[2]; int nv = 0;
    for (int t = 0; t < nt; t++) {
        int dig = toks[t][0] != 0; for (const char *c = toks[t]; *c; c++) if (!isdigit((unsigned char)*c)) dig = 0;
        if (!dig) continue;
        if (strlen(toks[t]) > 9) return 0;
        if (nv < 2) v[nv] = atoll(toks[t]);
        nv++;
    }
    if (nv != 2) return 0;
    char op = 0; int from = 0;
    for (int t = 0; t < nt && !op; t++) {
        const char *w = toks[t];
        if (!strcmp(w, "add") || !strcmp(w, "plus") || !strcmp(w, "added")) op = '+';
        else if (!strcmp(w, "minus") || !strcmp(w, "subtract") || !strcmp(w, "subtracted")) { op = '-'; for (int u = 0; u < nt; u++) if (!strcmp(toks[u], "from")) from = 1; }
        else if (!strcmp(w, "times") || !strcmp(w, "multiply") || !strcmp(w, "multiplied")) op = '*';
        else if (!strcmp(w, "divide") || !strcmp(w, "divided")) op = '/';
    }
    if (!op) {                                              /* a symbol straight between the two numbers: 3+4, 7 * 8 */
        for (const char *p = clean; *p && !op; p++) {
            if (!isdigit((unsigned char)*p)) continue;
            while (isdigit((unsigned char)*p)) p++;
            while (*p == ' ') p++;
            if ((*p == '+' || *p == '-' || *p == '*' || *p == '/') ) { const char *q = p + 1; while (*q == ' ') q++; if (isdigit((unsigned char)*q)) op = *p; }
            if (!op) { if (!*p) break; p--; }
        }
    }
    if (!op) return 0;
    long long a = v[0], b = v[1]; if (from) { long long t = a; a = b; b = t; }   /* "subtract 3 from 10" is 10 - 3 */
    static const char *const nm[] = { "plus", "minus", "times", "divided by" };
    const char *oname = op == '+' ? nm[0] : op == '-' ? nm[1] : op == '*' ? nm[2] : nm[3];
    if (op == '/' && b == 0) { snprintf(out, n, "I cannot divide %lld by zero.", a); return 1; }
    if (op == '/' && a % b != 0) { snprintf(out, n, "%lld divided by %lld is %lld with %lld left over.", a, b, a / b, a % b); return 1; }
    long long r = op == '+' ? a + b : op == '-' ? a - b : op == '*' ? a * b : a / b;
    snprintf(out, n, "%lld %s %lld is %lld.", a, oname, b, r);
    return 1;
}

/* ---- TOOLS (2026-12-14; book/30). The core starts no process: a RUNNER installed by the caller does (see hai_chat_core.h). ---- */
static hai_tool_runner_t g_tool_runner = NULL;
void hai_chat_set_tool_runner(hai_tool_runner_t fn) { g_tool_runner = fn; }

static const char *tl_skip(const char *s) { while (*s == ' ' || *s == '\t') s++; return s; }
/* the word w (case-insensitive) at *p, followed by a space or the end: advance past it */
static int tl_kw(const char **p, const char *w) {
    size_t n = strlen(w);
    if (strncasecmp(*p, w, n) != 0) return 0;
    char c = (*p)[n]; if (c && c != ' ' && c != '\t') return 0;
    *p = tl_skip(*p + n); return 1;
}
static void tl_trim(char *s) {                               /* trailing blanks, then one pair of surrounding quotes */
    size_t n = strlen(s); while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') || (s[0] == '\'' && s[n - 1] == '\'') || (s[0] == '`' && s[n - 1] == '`'))) { memmove(s, s + 1, n - 2); s[n - 2] = 0; }
}
static int tl_pathlike(const char *s) { return *s && !strchr(s, ' ') && (strchr(s, '.') || strchr(s, '/')); }
/* a quoted argument may hold spaces ("my notes.txt"); wasq says the whole argument was quoted */
static int tl_quoted(const char *s) { size_t n = strlen(s); while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--; return n >= 2 && (s[0] == '"' || s[0] == '\'' || s[0] == '`') && s[n - 1] == s[0]; }
static int tl_pathq(const char *s, int wasq) { return wasq ? (strchr(s, '.') != NULL || strchr(s, '/') != NULL) : tl_pathlike(s); }
static void tl_cp(char *dst, size_t cap, const char *src) { snprintf(dst, cap, "%.*s", (int)(cap - 1), src); }
/* Recognise a tool phrase. Forms (a leading / and "please" are allowed):
 *   read file P | read P (P has a . or /) | cat P | open P | show file P          -> read  a1=P
 *   ls [P] | list files [in P]                                                    -> ls    a1=P or ""
 *   grep PATTERN [in P] | search for PATTERN [in P]                               -> grep  a1=PATTERN a2=P or ""
 *   write file P with TEXT | write P with TEXT (P path-like) | create/save file P with TEXT   -> write   a1=P a2=TEXT
 *   replace file P with TEXT                                                      -> replace a1=P a2=TEXT
 * Returns 1 and fills verb/a1/a2, else 0 (an ordinary sentence such as "read a book" is NOT a tool phrase). */
static int tool_parse(const char *clean, char *verb, size_t vc, char *a1, size_t c1, char *a2, size_t c2) {
    const char *p = tl_skip(clean); int slash = 0;
    if (*p == '/') { slash = 1; p++; }
    tl_kw(&p, "please");
    a1[0] = a2[0] = verb[0] = 0;
    char rest[LINE];
    int had_file;
    if (tl_kw(&p, "read") || tl_kw(&p, "cat") || tl_kw(&p, "open") || tl_kw(&p, "show")) {
        had_file = tl_kw(&p, "file");
        tl_cp(rest, sizeof rest, p); int wasq = tl_quoted(rest); tl_trim(rest);
        if (!*rest || (strchr(rest, ' ') && !wasq)) return 0;
        if (!had_file && !slash && !tl_pathq(rest, wasq)) return 0;
        tl_cp(verb, vc, "read"); tl_cp(a1, c1, rest); return 1;
    }
    if (tl_kw(&p, "ls")) { tl_kw(&p, "in"); tl_cp(rest, sizeof rest, p); int wq = tl_quoted(rest); tl_trim(rest); if (strchr(rest, ' ') && !wq) return 0; tl_cp(verb, vc, "ls"); tl_cp(a1, c1, rest); return 1; }
    if (tl_kw(&p, "list")) {
        if (!(tl_kw(&p, "files") || tl_kw(&p, "file") || tl_kw(&p, "folder") || tl_kw(&p, "directory"))) return 0;
        tl_kw(&p, "in"); tl_cp(rest, sizeof rest, p); int wq2 = tl_quoted(rest); tl_trim(rest); if (strchr(rest, ' ') && !wq2) return 0;
        tl_cp(verb, vc, "ls"); tl_cp(a1, c1, rest); return 1;
    }
    int search = 0;
    if (tl_kw(&p, "grep") || (tl_kw(&p, "search") && tl_kw(&p, "for"))) search = 1;
    if (search) {
        tl_cp(rest, sizeof rest, p);
        if (!*tl_skip(rest)) return 0;
        char pat[LINE], path[LINE]; pat[0] = path[0] = 0;
        if (rest[0] == '"' || rest[0] == '\'' || rest[0] == '`') {
            char q = rest[0]; char *e = strchr(rest + 1, q);
            if (e) { *e = 0; tl_cp(pat, sizeof pat, rest + 1); const char *r = tl_skip(e + 1); tl_kw(&r, "in"); tl_cp(path, sizeof path, r); }
        }
        if (!pat[0]) {
            char *at = NULL; for (char *s = rest; (s = strcasestr(s, " in ")) != NULL; s += 4) at = s;   /* the LAST " in " */
            if (at && !strchr(tl_skip(at + 4), ' ')) { *at = 0; tl_cp(pat, sizeof pat, rest); tl_cp(path, sizeof path, tl_skip(at + 4)); }
            else tl_cp(pat, sizeof pat, rest);
        }
        tl_trim(pat); tl_trim(path);
        if (!pat[0]) return 0;
        tl_cp(verb, vc, "grep"); tl_cp(a1, c1, pat); tl_cp(a2, c2, path); return 1;
    }
    int isrep = 0, iswrite = 0;
    if (tl_kw(&p, "write") || tl_kw(&p, "create") || tl_kw(&p, "save")) iswrite = 1;
    else if (tl_kw(&p, "replace")) isrep = 1;
    if (iswrite || isrep) {
        had_file = tl_kw(&p, "file");
        if (isrep && !had_file && !slash) return 0;
        char path[LINE]; size_t k = 0; int pq = 0;
        if (p[0] == '"' || p[0] == '\'' || p[0] == '`') {              /* a quoted path may hold spaces */
            const char *e = strchr(p + 1, p[0]);
            if (e) { pq = 1; k = (size_t)(e - p) + 1; size_t m = (size_t)(e - p) - 1; if (m > sizeof path - 1) m = sizeof path - 1; memcpy(path, p + 1, m); path[m] = 0; }
        }
        if (!pq) { while (p[k] && p[k] != ' ' && k < sizeof path - 1) { path[k] = p[k]; k++; } path[k] = 0; }
        const char *r = tl_skip(p + k);
        if (!tl_kw(&r, "with") && !tl_kw(&r, "containing") && !slash) return 0;
        if (!*path || (!had_file && !slash && !tl_pathq(path, pq))) return 0;
        tl_cp(rest, sizeof rest, r); tl_trim(rest);
        tl_trim(path);
        tl_cp(verb, vc, isrep ? "replace" : "write"); tl_cp(a1, c1, path); tl_cp(a2, c2, rest); return 1;
    }
    return 0;
}

/* ---- PLANS (2026-12-14; book/30 section 9): a plan is a named chain of tool phrases joined by " then ", stored as a PLANDEF row in the person's own ledger.
 * Phrases: plan NAME: STEP then STEP | define plan NAME as STEPS | plans | list plans | show plan NAME | run plan NAME [with A B C] | forget plan NAME.
 * Rules: at most 8 steps and 32 plans; every step must itself be a tool phrase; a plan never runs another plan (no recursion) and has no loop or branch; the steps run in order and
 * STOP at the first refusal; a plan with a write or replace step is confirmed ONCE ("say yes to run all N steps"). ${last} (the previous step's output) and ${1} ${2} ${3} (the words after
 * "with") may appear ONLY as the text of a write or replace or as a grep pattern, never as a path: text read from a file cannot choose where a later step writes. ---- */
#define PLAN_MAXSTEPS 8
static int plan_parse(const char *clean, char *name, size_t nc, char *rest, size_t rc_) {
    const char *p = tl_skip(clean);
    if (*p == '/') p++;
    tl_kw(&p, "please");
    name[0] = rest[0] = 0;
    int kind = 0, def = 0;
    if (tl_kw(&p, "plans")) return *p ? 0 : 2;
    if (tl_kw(&p, "list")) return (tl_kw(&p, "plans") && !*p) ? 2 : 0;
    if (tl_kw(&p, "define")) { if (!tl_kw(&p, "plan")) return 0; def = 1; }
    else if (tl_kw(&p, "plan")) def = 2;
    else if (tl_kw(&p, "show")) { if (!tl_kw(&p, "plan")) return 0; kind = 3; }
    else if (tl_kw(&p, "run") || tl_kw(&p, "do")) { if (!tl_kw(&p, "plan")) return 0; kind = 4; }
    else if (tl_kw(&p, "forget") || tl_kw(&p, "delete")) { if (!tl_kw(&p, "plan")) return 0; kind = 5; }
    else return 0;
    size_t k = 0;
    while (p[k] && (isalnum((unsigned char)p[k]) || p[k] == '-') && k < nc - 1) { name[k] = (char)tolower((unsigned char)p[k]); k++; }
    name[k] = 0;
    if (k == 0 || k > 40) return 0;
    const char *q = tl_skip(p + k);
    if (def) {
        if (*q == ':') q++; else if (def == 1 && tl_kw(&q, "as")) { /* define plan NAME as STEPS */ } else return 0;
        q = tl_skip(q);
        if (!*q) return 0;
        tl_cp(rest, rc_, q); return 1;
    }
    if (kind == 4) { tl_kw(&q, "with"); tl_cp(rest, rc_, q); return 4; }
    return *q ? 0 : kind;
}
/* split steps on " then " (case-insensitive); returns the count, steps copied into st[][]; 0 on too many or none */
static int plan_split(const char *steps, char st[][400]) {
    int n = 0; const char *s = steps;
    for (;;) {
        const char *at = strcasestr(s, " then ");
        size_t len = at ? (size_t)(at - s) : strlen(s);
        if (n >= PLAN_MAXSTEPS) return 0;
        snprintf(st[n], 400, "%.*s", (int)(len < 399 ? len : 399), s);
        char *t = st[n]; while (*t == ' ') t++; if (t != st[n]) memmove(st[n], t, strlen(t) + 1);
        size_t l = strlen(st[n]); while (l > 0 && st[n][l - 1] == ' ') st[n][--l] = 0;
        if (!st[n][0]) return 0;
        n++;
        if (!at) break;
        s = at + 6;
    }
    return n;
}
/* a plan name as the chat grammar allows it: lowercase letters, digits and hyphens, 1 to 40 */
static int plan_name_ok(const char *s, char *out, size_t cap) {
    size_t k = 0; if (!s || !s[0]) return 0;
    for (const char *p = s; *p; p++) { if (!(isalnum((unsigned char)*p) || *p == '-') || k + 1 >= cap || k >= 40) return 0; out[k++] = (char)tolower((unsigned char)*p); }
    out[k] = 0; return k > 0;
}
static int plan_has_ph(const char *s) { return strstr(s, "${") != NULL; }
/* validate a whole plan text; returns the number of steps, or 0 with the reason in err */
static int plan_validate(const char *steps, char *err, size_t ec) {
    char st[PLAN_MAXSTEPS][400];
    int n = plan_split(steps, st);
    if (n == 0) { snprintf(err, ec, "a plan needs 1 to %d steps joined by \"then\", each a tool phrase", PLAN_MAXSTEPS); return 0; }
    for (int i = 0; i < n; i++) {
        char tv[16], a1[LINE], a2[LINE];
        if (!tool_parse(st[i], tv, sizeof tv, a1, sizeof a1, a2, sizeof a2)) { snprintf(err, ec, "step %d (\"%.60s\") is not a tool phrase", i + 1, st[i]); return 0; }
        for (const char *p = st[i]; (p = strstr(p, "${")) != NULL; p += 2) {
            const char *e = strchr(p, '}');
            if (!e || e - p - 2 > 4 || !(!strncmp(p + 2, "last", 4) || (p[2] >= '1' && p[2] <= '3' && p[3] == '}'))) { snprintf(err, ec, "step %d has an unknown placeholder (only ${last} ${1} ${2} ${3})", i + 1); return 0; }
            if (!strncmp(p + 2, "last", 4) && i == 0) { snprintf(err, ec, "step 1 cannot use ${last}: there is no earlier step"); return 0; }
        }
        int path_ph = (!strcmp(tv, "grep")) ? plan_has_ph(a2) : (!strcmp(tv, "write") || !strcmp(tv, "replace")) ? plan_has_ph(a1) : plan_has_ph(a1);
        int allowed_ph = (!strcmp(tv, "grep") && plan_has_ph(a1)) || ((!strcmp(tv, "write") || !strcmp(tv, "replace")) && plan_has_ph(a2));
        if (path_ph) { snprintf(err, ec, "step %d: a placeholder may only be the text of a write or replace or a grep pattern, never a path", i + 1); return 0; }
        if (!allowed_ph && plan_has_ph(st[i])) { snprintf(err, ec, "step %d: a placeholder is not allowed in a %s step", i + 1, tv); return 0; }
    }
    return n;
}
static int plan_changes_files(const char *steps) {
    char st[PLAN_MAXSTEPS][400]; int n = plan_split(steps, st);
    for (int i = 0; i < n; i++) { char tv[16], a1[LINE], a2[LINE]; if (tool_parse(st[i], tv, sizeof tv, a1, sizeof a1, a2, sizeof a2) && (!strcmp(tv, "write") || !strcmp(tv, "replace"))) return 1; }
    return 0;
}
static void plan_subst(const char *step, const char *last, char args[3][200], char *out, size_t cap) {
    size_t o = 0; const char *p = step;
    while (*p && o + 1 < cap) {
        if (p[0] == '$' && p[1] == '{') {
            const char *v = NULL;
            if (!strncmp(p + 2, "last}", 5)) { v = last; p += 7; }
            else if (p[2] >= '1' && p[2] <= '3' && p[3] == '}') { v = args[p[2] - '1']; p += 4; }
            if (v) { size_t l = strlen(v); if (l > cap - 1 - o) l = cap - 1 - o; memcpy(out + o, v, l); o += l; continue; }
        }
        out[o++] = *p++;
    }
    out[o] = 0;
}
typedef struct { char out[8192]; char log[8192]; char prop[1900]; int confirm; char said[240]; char why[300]; } plan_res_t;
/* run one tool phrase through the runner; fills res; returns the tool exit status */
static int plan_run_one(const char *datadir, const char *tv, const char *a1, const char *a2, char *res, size_t cap) {
    const char *args[2] = { a1, a2 };
    int na = !strcmp(tv, "grep") ? (a2[0] ? 2 : 1) : (!strcmp(tv, "write") || !strcmp(tv, "replace")) ? 2 : (a1[0] ? 1 : 0);
    return g_tool_runner(datadir, tv, args, na, res, cap);
}
static void plan_run(const char *datadir, const ledger_t *L, const char *name, const char *argtext, plan_res_t *R) {
    int pi = -1; for (int i = 0; i < L->nplan; i++) if (!strcmp(L->plan[i].name, name)) pi = i;
    if (pi < 0) { snprintf(R->out, sizeof R->out, "I have no plan called %s. (Say plans to list them.)", name); return; }
    char st[PLAN_MAXSTEPS][400]; int n = plan_split(L->plan[pi].steps, st);
    char args[3][200] = { "", "", "" }; { char tmp[LINE]; snprintf(tmp, sizeof tmp, "%s", argtext); char *sv = NULL; int a = 0; for (char *w = strtok_r(tmp, " ", &sv); w && a < 3; w = strtok_r(NULL, " ", &sv)) snprintf(args[a++], 200, "%.199s", w); }
    static char last[1600]; last[0] = 0;
    size_t lo = 0, go = 0; int done = 0; char lastverb[16] = "";
    char final_out[2000]; final_out[0] = 0;
    for (int i = 0; i < n; i++) {
        char stepbuf[LINE * 2]; plan_subst(st[i], last, args, stepbuf, sizeof stepbuf);
        char tv[16], a1[LINE], a2[LINE]; char res[8000] = ""; int rc;
        if (!tool_parse(stepbuf, tv, sizeof tv, a1, sizeof a1, a2, sizeof a2)) { lo += (size_t)snprintf(R->out + lo, sizeof R->out - lo, "step %d/%d: not a tool phrase after filling in the placeholders; stopped\n", i + 1, n); break; }
        rc = plan_run_one(datadir, tv, a1, a2, res, sizeof res);
        size_t rl = strlen(res); while (rl > 0 && (res[rl - 1] == '\n' || res[rl - 1] == ' ')) res[--rl] = 0;
        const char *status = rc == 0 ? "ok" : rc == 3 ? "refused" : "error";
        if (go < sizeof R->log - 800) go += (size_t)snprintf(R->log + go, sizeof R->log - go, "TOOL|%ld|%s|%.255s|%s|%zu\n", (long)time(NULL), tv, a1, status, rl);
        if (rc == 0) {
            if (lo < sizeof R->out - 400) lo += (size_t)snprintf(R->out + lo, sizeof R->out - lo, "step %d/%d %s %.80s: ok (%zu bytes)\n", i + 1, n, tv, a1, rl);
            snprintf(last, sizeof last, "%.1599s", res); snprintf(lastverb, sizeof lastverb, "%s", tv);
            snprintf(final_out, sizeof final_out, "%.1999s", res);
            done++;
        } else {
            const char *why = strncmp(res, "REFUSED ", 8) == 0 ? res + 8 : res;
            if (lo < sizeof R->out - 400) lo += (size_t)snprintf(R->out + lo, sizeof R->out - lo, "step %d/%d %s %.80s: %s: %.300s\nStopped here; the %d earlier step(s) already ran.\n", i + 1, n, tv, a1, status, why, done);
            break;
        }
    }
    if (done == n && final_out[0] && (!strcmp(lastverb, "read") || !strcmp(lastverb, "ls") || !strcmp(lastverb, "grep")) && lo < sizeof R->out - 2100)
        lo += (size_t)snprintf(R->out + lo, sizeof R->out - lo, "\n%s\n", final_out);
    if (go < sizeof R->log - 300) snprintf(R->log + go, sizeof R->log - go, "PLANRUN|%ld|%s|%s|%d|%d\n", (long)time(NULL), name, done == n ? "ok" : "stopped", done, n);
    snprintf(R->why, sizeof R->why, "plan %s: %d of %d steps ran, each through the sandbox and the permissions file; TOOL rows record the steps, not what they showed", name, done, n);
    snprintf(R->said, sizeof R->said, "(plan %.40s: %d of %d steps ran; the output is not stored in the ledger)", name, done, n);
}
/* one plan phrase: define, list, show, run, forget */
static void plan_do(const char *datadir, const ledger_t *L, int kind, const char *name, const char *rest, plan_res_t *R) {
    R->out[0] = R->log[0] = R->prop[0] = R->said[0] = R->why[0] = 0; R->confirm = 0;
    if (kind == 1) {
        char err[240]; int n = plan_validate(rest, err, sizeof err);
        int exists = 0; for (int i = 0; i < L->nplan; i++) if (!strcmp(L->plan[i].name, name)) exists = 1;
        if (!n) snprintf(R->out, sizeof R->out, "I cannot save that plan: %s.", err);
        else if (!exists && L->nplan >= 32) snprintf(R->out, sizeof R->out, "I cannot save that plan: I already hold 32 plans (forget one first).");
        else if (strlen(rest) > 1000) snprintf(R->out, sizeof R->out, "I cannot save that plan: it is longer than 1000 characters.");
        else {
            snprintf(R->log, sizeof R->log, "PLANDEF|%ld|%s|%.1000s|chat\n", (long)time(NULL), name, rest);
            snprintf(R->out, sizeof R->out, "Plan %s %s: %d step%s. Run it with: run plan %s%s", name, exists ? "replaced" : "saved", n, n == 1 ? "" : "s", name, (strstr(rest, "${1}") || strstr(rest, "${2}") || strstr(rest, "${3}")) ? " with <words for ${1} ${2} ${3}>" : "");
        }
        snprintf(R->said, sizeof R->said, "%.230s", R->out);
        snprintf(R->why, sizeof R->why, "a plan phrase: every step was checked to be a tool phrase before I saved a PLANDEF row; nothing ran");
    } else if (kind == 2) {
        if (L->nplan == 0) snprintf(R->out, sizeof R->out, "I hold no plans. (Say: plan NAME: STEP then STEP)");
        else { size_t o = (size_t)snprintf(R->out, sizeof R->out, "I hold %d plan%s:", L->nplan, L->nplan == 1 ? "" : "s");
            for (int i = 0; i < L->nplan && o < sizeof R->out - 120; i++) { char st[PLAN_MAXSTEPS][400]; int n = plan_split(L->plan[i].steps, st); o += (size_t)snprintf(R->out + o, sizeof R->out - o, "\n  %s (%d step%s)", L->plan[i].name, n, n == 1 ? "" : "s"); } }
        snprintf(R->said, sizeof R->said, "%.230s", R->out); snprintf(R->why, sizeof R->why, "listed the PLANDEF rows in the ledger");
    } else if (kind == 3 || kind == 5) {
        int pi = -1; for (int i = 0; i < L->nplan; i++) if (!strcmp(L->plan[i].name, name)) pi = i;
        if (pi < 0) snprintf(R->out, sizeof R->out, "I have no plan called %s.", name);
        else if (kind == 3) { char st[PLAN_MAXSTEPS][400]; int n = plan_split(L->plan[pi].steps, st); size_t o = (size_t)snprintf(R->out, sizeof R->out, "Plan %s:", name); for (int i = 0; i < n && o < sizeof R->out - 450; i++) o += (size_t)snprintf(R->out + o, sizeof R->out - o, "\n  %d. %s", i + 1, st[i]); }
        else { snprintf(R->log, sizeof R->log, "PLANDEL|%ld|%s\n", (long)time(NULL), name); snprintf(R->out, sizeof R->out, "Plan %s forgotten.", name); }
        snprintf(R->said, sizeof R->said, "%.230s", R->out); snprintf(R->why, sizeof R->why, "a plan phrase: %s", kind == 3 ? "showed the steps stored in the PLANDEF row" : "a PLANDEL row removes it");
    } else {
        int pi = -1; for (int i = 0; i < L->nplan; i++) if (!strcmp(L->plan[i].name, name)) pi = i;
        if (pi < 0) { snprintf(R->out, sizeof R->out, "I have no plan called %s. (Say plans to list them.)", name); snprintf(R->said, sizeof R->said, "%.230s", R->out); return; }
        if (plan_changes_files(L->plan[pi].steps)) {
            char st[PLAN_MAXSTEPS][400]; int n = plan_split(L->plan[pi].steps, st);
            size_t o = (size_t)snprintf(R->out, sizeof R->out, "Plan %s has %d step%s:", name, n, n == 1 ? "" : "s");
            for (int i = 0; i < n && o < sizeof R->out - 500; i++) o += (size_t)snprintf(R->out + o, sizeof R->out - o, "\n  %d. %.200s", i + 1, st[i]);
            snprintf(R->out + o, sizeof R->out - o, "\nIt changes files. The steps run in order and stop at the first refusal. Say yes to run all %d, or anything else to cancel.", n);
            snprintf(R->prop, sizeof R->prop, "TOOLPROP|%ld|plan|%.47s|%.1500s\n", (long)time(NULL), name, rest);
            R->confirm = 1; snprintf(R->said, sizeof R->said, "%.230s", R->out);
            snprintf(R->why, sizeof R->why, "plan %s changes files, so I asked first and wrote a TOOLPROP row (nothing has run yet)", name);
        } else plan_run(datadir, L, name, rest, R);
    }
}

int hai_chat_turn(const char *datadir, const char *ledger, const char *input, char *out, size_t out_len) {
    static concept_t cs[MAXC]; static reply_t rs[MAXC]; static next_t ns[64];
    static ledger_t L;
    int nc = load_concepts(datadir, cs, MAXC), nr = load_replies(datadir, rs, MAXC), nn = load_next(datadir, ns, 64);
    if (nc < 0 || nr < 0 || nn < 0) { snprintf(out, out_len, "setup missing under %s", datadir); return 2; }
    long input_max = rule_long(datadir, "input_max", 0), options_max = rule_long(datadir, "options_max", 0);
    if (input_max <= 0 || options_max <= 0) { snprintf(out, out_len, "setup missing rules"); return 2; }

    char clean[LINE];
    snprintf(clean, sizeof clean, "%s", input ? input : "");
    for (char *p = clean; *p; p++) if (*p == '|' || *p == '\n' || *p == '\r') *p = ' ';
    char tool_line[LINE]; snprintf(tool_line, sizeof tool_line, "%s", clean);      /* tool phrases are parsed from the UNTRUNCATED line (a write may carry text longer than input_max) */
    if ((long)strlen(clean) > input_max) clean[input_max] = 0;

    if (replay(ledger, 0, &L, datadir) != 0) { snprintf(out, out_len, "seed refers to an unknown concept (see chat/data/seeds.pdl)"); return 2; }

    /* classify: most matched tokens wins; a tie goes to the higher weight, then to file order */
    static char toks[64][64];
    int nt = tokens(clean, toks, 64);
    int best = -1, best_hits = 0; double best_w = -1;
    for (int c = 0; c < nc; c++) {
        int hits = 0;
        for (int t = 0; t < nt; t++)
            for (int w = 0; w < cs[c].nw; w++)
                if (strcmp(toks[t], cs[c].words[w]) == 0) { hits++; break; }
        for (int t = 0; t < nt; t++)                                  /* words the person aliased onto this concept */
            for (int a = 0; a < L.nalias; a++)
                if (strcmp(L.alias[a].concept, cs[c].id) == 0 && strcmp(toks[t], L.alias[a].word) == 0) { hits++; break; }
        double w = weight_of(L.concepts, L.nconcepts, cs[c].id);
        if (hits > best_hits || (hits == best_hits && hits > 0 && w > best_w)) { best_hits = hits; best = c; best_w = w; }
    }
    const char *concept = best >= 0 ? cs[best].id : "none";
    /* confidence: how much of the input matched the chosen concept, times how much that concept is trusted */
    int conf = (nt > 0 && best_hits > 0) ? (int)((100.0 * best_hits / nt) * best_w + 0.5) : 0;
    /* WHY: a plain-language record of how this reply was decided (written to the ledger, shown in the window, dumped for tutorials) */
    char why[600] = "";
    if (best >= 0) {
        char m[240] = "";
        for (int t = 0; t < nt; t++) {
            int hit = 0;
            for (int w = 0; w < cs[best].nw && !hit; w++) if (strcmp(toks[t], cs[best].words[w]) == 0) hit = 1;
            for (int a = 0; a < L.nalias && !hit; a++) if (strcmp(L.alias[a].concept, cs[best].id) == 0 && strcmp(toks[t], L.alias[a].word) == 0) hit = 1;
            if (hit && strlen(m) + strlen(toks[t]) + 6 < sizeof m) { char piece[96]; snprintf(piece, sizeof piece, "%s\"%s\"", m[0] ? ", " : "", toks[t]); strcat(m, piece); }
        }
        snprintf(why, sizeof why, "matched %s as %s: %d of %d words x trust %.2f = %d%%", m, cs[best].id, best_hits, nt, best_w, conf);
    } else snprintf(why, sizeof why, "no word matched any meaning I know");

    /* FSM: the first NEXT row for this state and concept (or *) wins */
    char to[32] = "", action[32] = "none";
    for (int i = 0; i < nn; i++) {
        if (strcmp(ns[i].from, L.state) != 0) continue;
        if (strcmp(ns[i].concept, "*") != 0 && strcmp(ns[i].concept, concept) != 0) continue;
        snprintf(to, sizeof to, "%s", ns[i].to);
        snprintf(action, sizeof action, "%s", ns[i].action);
        break;
    }
    if (!to[0]) snprintf(to, sizeof to, "%s", L.state);

    char typed[64] = "";
    if (strcmp(action, "store_name") == 0 && nt > 0) snprintf(typed, sizeof typed, "%s", toks[0]);

    char reply_id[64] = "r_fallback";
    if (best >= 0) snprintf(reply_id, sizeof reply_id, "%s", cs[best].reply);
    if (strcmp(L.state, "await_name") == 0 && strcmp(action, "store_name") == 0) snprintf(reply_id, sizeof reply_id, "r_named");
    if (strcmp(L.state, "done") == 0) snprintf(reply_id, sizeof reply_id, "r_done");
    {   /* 2026-12-13 names: "what is my name" was stored AS the name ("Nice to meet you, what."). A question or a filler-led reply is not a name; "my name is X" stores X; "what is my name" recalls it. */
        int my_name_is = nt >= 4 && !strcmp(toks[0], "my") && !strcmp(toks[1], "name") && !strcmp(toks[2], "is");
        int ask_my_name = nt >= 3 && !strcmp(toks[nt - 2], "my") && !strcmp(toks[nt - 1], "name") && (!strcmp(toks[0], "what") || !strcmp(toks[0], "whats") || !strcmp(toks[0], "who"));
        if (strcmp(L.state, "await_name") == 0 && strcmp(action, "store_name") == 0) {
            if (my_name_is) snprintf(typed, sizeof typed, "%s", toks[3]);
            else if (ask_my_name || (nt > 1 && (looks_like_question(clean) || is_stop(datadir, toks[0])))) { snprintf(action, sizeof action, "none"); typed[0] = 0; snprintf(reply_id, sizeof reply_id, "r_ask_name"); snprintf(to, sizeof to, "await_name"); }
        } else if (strcmp(L.state, "await_name") != 0 && strcmp(L.state, "done") != 0 && strcmp(L.state, "await_meaning") != 0) {
            if (my_name_is) { snprintf(action, sizeof action, "store_name"); snprintf(typed, sizeof typed, "%s", toks[3]); snprintf(reply_id, sizeof reply_id, "r_named"); snprintf(to, sizeof to, "%s", L.state); }
            else if (ask_my_name) {
                if (L.name[0]) { snprintf(reply_id, sizeof reply_id, "r_yourname"); snprintf(action, sizeof action, "none"); snprintf(to, sizeof to, "%s", L.state); }
                else { snprintf(reply_id, sizeof reply_id, "r_noname"); snprintf(action, sizeof action, "none"); snprintf(to, sizeof to, "await_name"); }
            }
        }
    }

    /* TOOLS (2026-12-14, book/30): a tool phrase (read, ls, grep) runs through the runner; a write or replace is PROPOSED first (a dry-run check, a TOOLPROP row, state await_confirm)
     * and runs only when the NEXT line is a yes. Anything else cancels. The tool output goes to the person, never into the ledger (the ledger gets a TOOL row with status and size).
     * No runner (the school op, the web engine): every tool phrase gets the fixed reply r_tools_off. */
    char tool_out[8192] = "", tool_said[240] = "", tool_log[8192] = "", tool_prop[1900] = "", tool_concept[64] = "";
    int tool_done = 0;
    if (strcmp(L.state, "await_name") != 0 && strcmp(L.state, "done") != 0) {      /* in await_meaning only a real tool phrase gets through: it dismisses the pending question */
        char tv[16], a1[LINE], a2[LINE];
        int awaiting = strcmp(L.state, "await_confirm") == 0, cancelled_earlier = 0;
        int parsed = tool_parse(tool_line, tv, sizeof tv, a1, sizeof a1, a2, sizeof a2);
        int pk = 0; char pname[48] = "", prest[LINE] = "";
        if (!parsed) pk = plan_parse(tool_line, pname, sizeof pname, prest, sizeof prest);      /* a plan phrase (define, list, show, run, forget) */
        if (awaiting && (parsed || pk)) { awaiting = 0; cancelled_earlier = 1; }      /* a NEW tool phrase cancels the pending write and runs */
        else if (awaiting) parsed = 0;
        if (awaiting || parsed || pk) {
            char res[8000] = ""; int rc = 0, ran = 0; char used[16] = "", usedarg[256] = "";
            tool_done = 1; conf = 100; snprintf(action, sizeof action, "none"); typed[0] = 0;
            snprintf(reply_id, sizeof reply_id, "r_tool"); snprintf(to, sizeof to, "idle");
            if (awaiting) {
                static const char *const yes[] = { "yes", "y", "yep", "yeah", "confirm", "ok", "okay", "sure", NULL };
                int is_yes = 0; for (int i = 0; yes[i]; i++) if (nt >= 1 && nt <= 2 && strcmp(toks[0], yes[i]) == 0) is_yes = 1;
                if (nt == 2 && strcmp(toks[0], "do") == 0 && strcmp(toks[1], "it") == 0) is_yes = 1;
                if (!L.prop_verb[0]) { snprintf(tool_out, sizeof tool_out, "There was nothing to confirm."); snprintf(tool_concept, sizeof tool_concept, "tool:cancel"); }
                else if (is_yes && g_tool_runner) {
                    if (!strcmp(L.prop_verb, "plan")) {      /* the confirmed plan: all its steps, in order, stopping at the first refusal */
                        static plan_res_t PRY; PRY.out[0] = PRY.log[0] = PRY.prop[0] = PRY.said[0] = PRY.why[0] = 0;
                        plan_run(datadir, &L, L.prop_path, L.prop_text, &PRY);
                        snprintf(tool_out, sizeof tool_out, "%s", PRY.out); snprintf(tool_log, sizeof tool_log, "%s", PRY.log); snprintf(tool_said, sizeof tool_said, "%s", PRY.said);
                        if (PRY.why[0]) snprintf(why, sizeof why, "%s", PRY.why);
                        snprintf(tool_concept, sizeof tool_concept, "tool:plan");
                    } else {
                    const char *args[2] = { L.prop_path, L.prop_text };
                    rc = g_tool_runner(datadir, L.prop_verb, args, 2, res, sizeof res); ran = 1;
                    snprintf(used, sizeof used, "%s", L.prop_verb); snprintf(usedarg, sizeof usedarg, "%s", L.prop_path);
                    snprintf(tool_concept, sizeof tool_concept, "tool:%.12s", used);
                    }
                } else { snprintf(tool_out, sizeof tool_out, "OK, I did not change any file. (Say the command again if you still want it.)"); snprintf(tool_concept, sizeof tool_concept, "tool:cancel"); }
            } else if (!g_tool_runner || g_tool_runner(datadir, "status", NULL, 0, res, sizeof res) != 0) {
                snprintf(reply_id, sizeof reply_id, "r_tools_off"); snprintf(to, sizeof to, "%s", cancelled_earlier ? "idle" : L.state); conf = 0; snprintf(tool_concept, sizeof tool_concept, "tool:off");
                snprintf(why, sizeof why, "this is a tool phrase, but tools are off here (no runner or no sandbox is configured), so I said so");
                res[0] = 0;
            } else if (pk) {
                static plan_res_t PR;
                plan_do(datadir, &L, pk, pname, prest, &PR);
                snprintf(tool_out, sizeof tool_out, "%s", PR.out); snprintf(tool_log, sizeof tool_log, "%s", PR.log); snprintf(tool_prop, sizeof tool_prop, "%s", PR.prop);
                snprintf(tool_said, sizeof tool_said, "%s", PR.said);
                if (PR.why[0]) snprintf(why, sizeof why, "%s", PR.why);
                if (PR.confirm) snprintf(to, sizeof to, "await_confirm");
                snprintf(tool_concept, sizeof tool_concept, "tool:plan");
                res[0] = 0; ran = 0;
            } else if (!strcmp(tv, "write") || !strcmp(tv, "replace")) {
                const char *cargs[3] = { tv, a1, a2 };
                rc = g_tool_runner(datadir, "check", cargs, 3, res, sizeof res);
                snprintf(used, sizeof used, "%s", tv); snprintf(usedarg, sizeof usedarg, "%.255s", a1); snprintf(tool_concept, sizeof tool_concept, "tool:%.12s", tv);
                if (rc == 0) {
                    const char *what = strncmp(res, "OK would ", 9) == 0 ? res + 9 : res;
                    char w2[400]; snprintf(w2, sizeof w2, "%.390s", what); for (char *q = w2 + strlen(w2); q > w2 && (q[-1] == '\n' || q[-1] == ' '); ) *--q = 0;
                    snprintf(tool_out, sizeof tool_out, "I would %s. Say yes to do it, or anything else to cancel.", w2);
                    snprintf(to, sizeof to, "await_confirm");
                    snprintf(tool_prop, sizeof tool_prop, "TOOLPROP|%ld|%s|%.255s|%.1500s\n", (long)time(NULL), tv, a1, a2);
                    snprintf(tool_said, sizeof tool_said, "%.230s", tool_out);
                    snprintf(why, sizeof why, "tool %.15s %.200s: the permissions file and the sandbox allow it; I asked first and wrote a TOOLPROP row (nothing has been changed yet)", tv, a1);
                    res[0] = 0; rc = 0; ran = 0;
                } else ran = 1;
            } else {
                const char *args[2] = { a1, a2 };
                int na = !strcmp(tv, "grep") ? (a2[0] ? 2 : 1) : (a1[0] ? 1 : 0);
                rc = g_tool_runner(datadir, tv, args, na, res, sizeof res); ran = 1;
                snprintf(used, sizeof used, "%s", tv); snprintf(usedarg, sizeof usedarg, "%.255s", a1); snprintf(tool_concept, sizeof tool_concept, "tool:%.12s", tv);
            }
            if (ran) {
                size_t rl = strlen(res); while (rl > 0 && (res[rl - 1] == '\n' || res[rl - 1] == ' ')) res[--rl] = 0;
                const char *status = rc == 0 ? "ok" : rc == 3 ? "refused" : "error";
                if (rc == 0) snprintf(tool_out, sizeof tool_out, "%s", res);
                else if (strncmp(res, "REFUSED ", 8) == 0) snprintf(tool_out, sizeof tool_out, "I cannot do that: %.7900s", res + 8);
                else snprintf(tool_out, sizeof tool_out, "That did not work: %.7900s", res);
                int secret = rc == 0 && (!strcmp(used, "read") || !strcmp(used, "ls") || !strcmp(used, "grep"));   /* what a read shows is not copied into the ledger */
                if (secret) snprintf(tool_said, sizeof tool_said, "(tool %.12s %.150s: %zu bytes shown; the output is not stored in the ledger)", used, usedarg, strlen(tool_out));
                else snprintf(tool_said, sizeof tool_said, "%.230s", tool_out);
                snprintf(tool_log, sizeof tool_log, "TOOL|%ld|%s|%.255s|%s|%zu\n", (long)time(NULL), used, usedarg, status, strlen(res));
                snprintf(why, sizeof why, "tool %s %s: the permissions file and the sandbox decided (%s); a TOOL row records it, not the output", used, usedarg, status);
            } else if (!tool_said[0] && tool_out[0]) snprintf(tool_said, sizeof tool_said, "%.230s", tool_out);
            if (cancelled_earlier && tool_out[0]) {
                char pre[8192]; snprintf(pre, sizeof pre, "(I did not change the earlier file.)\n%.8100s", tool_out); snprintf(tool_out, sizeof tool_out, "%s", pre);
            }
            if (!tool_concept[0]) snprintf(tool_concept, sizeof tool_concept, "tool");
            concept = tool_concept;
        }
    }

    /* the teach loop: a pending question is answered; a taught word is recognised; an unknown content word is asked about */
    char tword[64] = "", tmean[200] = "", ov_concept[96] = "";
    if (!tool_done && rule_long(datadir, "teach_enabled", 0) > 0 && strcmp(L.state, "await_name") != 0 && strcmp(L.state, "done") != 0) {
        long minlen = rule_long(datadir, "teach_min_len", 3); if (minlen < 1) minlen = 3;
        long mult = rule_long(datadir, "attn_high_mult", 1); if (mult < 1) mult = 1;
        if (strcmp(L.state, "await_meaning") == 0 && L.pending[0]) {
            snprintf(tword, sizeof tword, "%s", L.pending);
            snprintf(ov_concept, sizeof ov_concept, "teach"); concept = ov_concept;
            snprintf(to, sizeof to, "idle");
            if (nt == 1 && strcmp(toks[0], "skip") == 0) { snprintf(reply_id, sizeof reply_id, "r_skipped"); snprintf(action, sizeof action, "none"); typed[0] = 0; conf = 0; }
            else if (nt > 0 && first_person(toks[0])) { snprintf(reply_id, sizeof reply_id, "r_not_meaning"); snprintf(action, sizeof action, "ask_word"); snprintf(typed, sizeof typed, "%s", tword); conf = 0; snprintf(to, sizeof to, "await_meaning"); }   /* a statement about the person is not what the word means */
            else if (looks_like_question(clean)) { snprintf(reply_id, sizeof reply_id, "r_ask_meaning"); snprintf(action, sizeof action, "ask_word"); snprintf(typed, sizeof typed, "%s", tword); conf = 0; snprintf(to, sizeof to, "await_meaning"); }   /* ask_word keeps the word pending: with action none the replay dropped it and "skip" was answered as a taught word (found by the dialogue check, 2026-12-13) */
            else { snprintf(reply_id, sizeof reply_id, "r_learned"); snprintf(action, sizeof action, "store_meaning"); snprintf(typed, sizeof typed, "%s", tword); snprintf(tmean, sizeof tmean, "%s", clean); conf = 100; }
            if (strcmp(action, "store_meaning") == 0) snprintf(why, sizeof why, "I asked what \"%s\" means, so I stored your whole answer as its meaning (certain: you told me)", tword);
            else if (strcmp(to, "await_meaning") == 0) snprintf(why, sizeof why, "I asked what \"%s\" means, and you gave a question or a statement about yourself instead: that is not a meaning, so I stored nothing and kept asking", tword);
            else snprintf(why, sizeof why, "I asked what \"%s\" means and you passed, so nothing was stored", tword);
        } else if (hai_calc(clean, toks, nt, tmean, sizeof tmean)) {      /* TOOL calc: two numbers and an operator are computed, not looked up (pure function, logged as tool:calc) */
            snprintf(tword, sizeof tword, "calc"); snprintf(ov_concept, sizeof ov_concept, "tool:calc"); concept = ov_concept;
            snprintf(reply_id, sizeof reply_id, "r_said"); snprintf(to, sizeof to, "%s", L.state); snprintf(action, sizeof action, "none"); typed[0] = 0; conf = 100;
            snprintf(why, sizeof why, "two numbers and an operator: I computed it with the calc tool (a pure function, nothing was run)");
        } else {
            int ncontent = 0; for (int t = 0; t < nt; t++) if (!is_stop(datadir, toks[t])) ncontent++;
            int hit_idx = -1, hits = 0, marked_hit = 0, best_key = 0;
            /* Every taught word is a candidate where it matches the tokens: key = 2 x span + 1 if the match is exact (not a plural). The highest key wins
             * ("primary color" beats "color"; "color blends" beats the exact word "color"; exact beats plural on a tie; among equals the first in the
             * sentence, as before). hits counts only candidates as strong as the winner, so a sentence with only single exact words scores as it always did. */
            for (int t = 0; t < nt; t++) for (int k = 0; k < L.ntaught; k++) {
                int exact = 0, sp = taught_span(toks, nt, t, L.taught[k].word, &exact);
                if (!sp) continue;
                int key = 2 * sp + exact;
                if (key > best_key) { best_key = key; hit_idx = k; hits = 0; marked_hit = 0; }
                if (key == best_key) {
                    hits++;
                    for (int m = 0; m < L.nmarked; m++) if (strcmp(L.marked[m], L.taught[k].word) == 0) marked_hit = 1;
                }
            }
            /* 2026-12-13: compare with the built-in match counted on CONTENT words only: "what is a menu" matched the help concept on "what" and "menu" (2) and beat the taught word (1)
             * although "what" is filler. When the person types a command's own name (help, nav, hi ...) the built-in wins a tie, so teaching "help" never hides the help command. */
            int bcontent = 0, cmd_named = 0;
            if (best >= 0) for (int t = 0; t < nt; t++) {
                int on = 0; for (int w = 0; w < cs[best].nw; w++) if (strcmp(toks[t], cs[best].words[w]) == 0) on = 1;
                for (int a = 0; a < L.nalias; a++) if (strcmp(L.alias[a].concept, cs[best].id) == 0 && strcmp(toks[t], L.alias[a].word) == 0) on = 1;
                if (on && !is_stop(datadir, toks[t])) bcontent++;
                if (strcmp(toks[t], cs[best].id) == 0) cmd_named = 1;
            }
            if (hit_idx >= 0 && best < 0 && reasoning_question(toks, nt)) {      /* a why or how question is not a definition request: say so, name the one word I know */
                snprintf(tword, sizeof tword, "%s", L.taught[hit_idx].word); snprintf(tmean, sizeof tmean, "%s", L.taught[hit_idx].meaning);
                snprintf(ov_concept, sizeof ov_concept, "limit"); concept = ov_concept;
                snprintf(reply_id, sizeof reply_id, "r_limit"); snprintf(to, sizeof to, "%s", L.state); snprintf(action, sizeof action, "none"); typed[0] = 0; conf = 0;
                snprintf(why, sizeof why, "this is a why or how question, not a request for a meaning: I can only say what words mean, so I said that and named the one taught word I found, \"%s\"", tword);
            } else if (hit_idx >= 0 && (cmd_named ? hits > best_hits : hits >= bcontent)) {      /* a taught word beats a weaker or equal built-in match */
                snprintf(tword, sizeof tword, "%s", L.taught[hit_idx].word); snprintf(tmean, sizeof tmean, "%s", L.taught[hit_idx].meaning);
                snprintf(ov_concept, sizeof ov_concept, "taught:%s", tword); concept = ov_concept;
                snprintf(reply_id, sizeof reply_id, "r_taught"); snprintf(to, sizeof to, "%s", L.state);
                for (int k = 0; k < L.nsay; k++) {
                    if (strcmp(L.say[k].word, tword) != 0) continue;
                    snprintf(reply_id, sizeof reply_id, "r_said"); snprintf(tmean, sizeof tmean, "%s", L.say[k].text);
                }
                snprintf(action, sizeof action, "none"); typed[0] = 0;
                double w = weight_of(L.concepts, L.nconcepts, ov_concept);
                double c = 100.0 * hits * (marked_hit ? mult : 1) / (ncontent > 0 ? ncontent : 1) * w;
                conf = c > 100 ? 100 : (int)(c + 0.5);
                snprintf(why, sizeof why, "you taught me \"%s\"%s: %d hit of %d content words%s x trust %.2f = %d%%", tword, tmean[0] ? "" : " (no meaning, only an answer)", hits, ncontent > 0 ? ncontent : 1,
                         marked_hit ? " (marked: counts x2 or more)" : "", w, conf);
            } else if (best < 0) {
                int pick = -1, pick_marked = 0; size_t pick_len = 0;
                for (int t = 0; t < nt; t++) {
                    if ((long)strlen(toks[t]) < minlen || is_stop(datadir, toks[t])) continue;
                    int known = 0; for (int c = 0; c < nc && !known; c++) for (int w = 0; w < cs[c].nw; w++) if (strcmp(toks[t], cs[c].words[w]) == 0) known = 1;
                    for (int a = 0; a < L.nalias && !known; a++) if (strcmp(L.alias[a].word, toks[t]) == 0) known = 1;
                    if (known) continue;
                    int mk = 0; for (int m = 0; m < L.nmarked; m++) if (strcmp(L.marked[m], toks[t]) == 0) mk = 1;
                    if (pick < 0 || (mk && !pick_marked) || (mk == pick_marked && strlen(toks[t]) > pick_len)) { pick = t; pick_marked = mk; pick_len = strlen(toks[t]); }
                }
                if (pick >= 0) {
                    snprintf(tword, sizeof tword, "%s", toks[pick]);
                    snprintf(ov_concept, sizeof ov_concept, "ask"); concept = ov_concept;
                    snprintf(reply_id, sizeof reply_id, "r_ask_meaning"); snprintf(to, sizeof to, "await_meaning");
                    snprintf(action, sizeof action, "ask_word"); snprintf(typed, sizeof typed, "%s", tword); conf = 0;
                    snprintf(why, sizeof why, "\"%s\" is a content word that is not a keyword, an alias or a taught word, so I ask what it means", tword);
                }
            }
        }
    }

    /* /act (propose-only): a word the person bound to an allow-listed action id gets the command PROPOSED, slots filled where they parse (the first number fills <n>), the rest named.
     * Nothing is executed, ever: the reply is text. Not while a name or a meaning is being asked for. */
    char act_text[512] = "";
    if (!tool_done && strcmp(L.state, "await_name") != 0 && strcmp(L.state, "done") != 0 && strcmp(L.state, "await_meaning") != 0) {
        for (int t = 0; t < nt && !act_text[0]; t++) for (int k = 0; k < L.nact && !act_text[0]; k++) {
            if (strcmp(toks[t], L.act[k].word) != 0) continue;
            char cmd[400]; if (!act_lookup(datadir, L.act[k].id, cmd, sizeof cmd, NULL, 0)) continue;   /* a bound id that left the allow-list proposes nothing */
            char num[24] = ""; for (int u = 0; u < nt && !num[0]; u++) { int dig = toks[u][0] != 0; for (const char *c = toks[u]; *c; c++) if (!isdigit((unsigned char)*c)) dig = 0; if (dig && strlen(toks[u]) < sizeof num) snprintf(num, sizeof num, "%s", toks[u]); }
            char *ph = strstr(cmd, "<n>");
            if (ph && num[0]) { char tmp[400]; snprintf(tmp, sizeof tmp, "%.*s%s%s", (int)(ph - cmd), cmd, num, ph + 3); snprintf(cmd, sizeof cmd, "%s", tmp); }
            char need[160] = ""; size_t no = 0;
            for (const char *p = cmd; (p = strchr(p, '<')) != NULL; ) { const char *q = strchr(p, '>'); if (!q) break; if (no + (size_t)(q - p) + 3 < sizeof need) no += (size_t)snprintf(need + no, sizeof need - no, "%s%.*s", no ? ", " : "", (int)(q - p - 1), p + 1); p = q + 1; }
            snprintf(act_text, sizeof act_text, "For \"%s\" I would propose: %s%s%s%s. I only propose it; I never run anything from this chat.", toks[t], cmd, need[0] ? " (still to fill in: " : "", need, need[0] ? ")" : "");
            snprintf(ov_concept, sizeof ov_concept, "act:%s", L.act[k].word); concept = ov_concept;
            snprintf(reply_id, sizeof reply_id, "r_act"); snprintf(to, sizeof to, "%s", L.state);
            snprintf(action, sizeof action, "none"); typed[0] = 0; conf = 100;
            snprintf(why, sizeof why, "you bound \"%s\" to the action %s, so I propose its command as text (certain: you told me; nothing is executed)", L.act[k].word, L.act[k].id);
        }
    }

    char text[512] = "";
    for (int i = 0; i < nr; i++) if (strcmp(rs[i].id, reply_id) == 0) { snprintf(text, sizeof text, "%s", rs[i].text); break; }
    if (!text[0]) snprintf(text, sizeof text, "I don't know that yet.");
    if (act_text[0]) snprintf(text, sizeof text, "%s", act_text);
    if (tool_done && tool_said[0]) snprintf(text, sizeof text, "%.511s", tool_said);   /* the ledger gets the short text; the person gets tool_out below */

    if (tword[0]) { fill(text, sizeof text, "word", tword); fill(text, sizeof text, "meaning", tmean); fill(text, sizeof text, "say", tmean); }
    char *nm = strstr(text, "{name}");
    if (nm) {
        char who[64];
        if (strcmp(action, "store_name") == 0) snprintf(who, sizeof who, "%s", typed);
        else snprintf(who, sizeof who, "%s", L.name);
        char tmp[512]; size_t pre = (size_t)(nm - text);
        snprintf(tmp, sizeof tmp, "%.*s%s%s", (int)pre, text, who, nm + 6);
        snprintf(text, sizeof text, "%s", tmp);
    }

    if (strcmp(reply_id, "r_fallback") == 0 && strncmp(why, "no word matched", 15) == 0) snprintf(why, sizeof why, "no word matched any meaning I know and there is no new content word to ask about, so I offer my top options");
    if (strcmp(reply_id, "r_fallback") == 0) {
        /* options: concepts by weight, highest first; ties keep file order */
        int order[MAXC]; for (int i = 0; i < nc; i++) order[i] = i;
        for (int i = 1; i < nc; i++) {                     /* stable insertion sort, by weight */
            int v = order[i]; double wv = weight_of(L.concepts, L.nconcepts, cs[v].id); int j = i - 1;
            while (j >= 0 && weight_of(L.concepts, L.nconcepts, cs[order[j]].id) < wv) { order[j + 1] = order[j]; j--; }
            order[j + 1] = v;
        }
        char opts[256] = ""; int shown = 0;
        for (int k = 0; k < nc && shown < options_max; k++) {
            char piece[96]; snprintf(piece, sizeof piece, "%s[%d] %s", shown ? " " : "", shown + 1, cs[order[k]].label);
            strncat(opts, piece, sizeof opts - strlen(opts) - 1);
            shown++;
        }
        char full[512]; snprintf(full, sizeof full, "%s Did you mean: %s?", text, opts);
        snprintf(text, sizeof text, "%s", full);
    }

    FILE *f = fopen(ledger, "a");
    if (!f) { snprintf(out, out_len, "cannot write chat ledger"); return 3; }
    if (tool_prop[0]) fputs(tool_prop, f);
    fprintf(f, "TURN|%ld|%s|%s|%s|%s|%s|%s|%d\n", (long)time(NULL), clean, concept, reply_id, to, action, typed, conf);
    {   /* SAID: what hai actually said this turn (a recorded fact), so a window shows the transcript without re-deriving it */
        char said[512]; snprintf(said, sizeof said, "%s", text);
        for (char *p = said; *p; p++) if (*p == '|' || *p == '\n') *p = '/';
        fprintf(f, "SAID|%ld|%d|%s\n", (long)time(NULL), L.turns + 1, said);
        for (char *p = why; *p; p++) if (*p == '|' || *p == '\n') *p = '/';
        fprintf(f, "WHY|%ld|%d|%s\n", (long)time(NULL), L.turns + 1, why);
    }
    if (tool_log[0]) fputs(tool_log, f);
    fclose(f);

    char conftxt[64]; snprintf(conftxt, sizeof conftxt, " (confidence %d%%)", conf);
    if (strlen(text) + strlen(conftxt) < sizeof text) strcat(text, conftxt);
    if (tool_done && tool_out[0]) {   /* a tool result is shown as is, with no confidence suffix; if it does not fit it is cut AND says so */
        size_t tl = strlen(tool_out);
        snprintf(out, out_len, "%s", tool_out);
        if (tl >= out_len && out_len > 120) {
            char note[120]; int nn = snprintf(note, sizeof note, "\n[output cut here: %zu of %zu bytes shown]", out_len, tl);
            if (nn > 0 && (size_t)nn < sizeof note) {
                size_t shown = out_len - 1 - (size_t)nn;
                nn = snprintf(note, sizeof note, "\n[output cut here: %zu of %zu bytes shown]", shown, tl);
                if (nn > 0 && (size_t)nn <= out_len - 1 - shown) memcpy(out + shown, note, (size_t)nn + 1);
            }
        }
    }
    else snprintf(out, out_len, "%s", text);
    if (strcmp(to, "done") == 0 && strcmp(L.state, "done") != 0) return 1;
    return 0;
}

int hai_chat_grade(const char *datadir, const char *ledger, int grade, long now, char *out, size_t out_len) {
    if (grade < 0 || grade > 4) { snprintf(out, out_len, "grade must be 0 to 4"); return 4; }
    char key[64], path[1024];
    long cap = rule_long(datadir, "grade_daily_cap", 0);
    if (cap <= 0) { snprintf(out, out_len, "setup missing rule grade_daily_cap"); return 2; }
    snprintf(key, sizeof key, "grade_%d_reward", grade);
    long reward = rule_long(datadir, key, -1); if (!rule_found) { snprintf(out, out_len, "setup missing rule %s", key); return 2; }
    snprintf(key, sizeof key, "grade_%d_punish", grade);
    long punish = rule_long(datadir, key, -1); if (!rule_found) { snprintf(out, out_len, "setup missing rule %s", key); return 2; }
    (void)path;

    long day = now / 86400;
    ledger_t L; if (replay(ledger, day, &L, datadir) != 0) { snprintf(out, out_len, "seed refers to an unknown concept"); return 2; }
    if (L.turns == 0 || L.last_concept[0] == 0) { snprintf(out, out_len, "no reply to grade yet"); return 5; }
    if (L.last_graded_turn == L.turns) { snprintf(out, out_len, "this reply is already graded"); return 7; }
    if (L.grades_today >= cap) { snprintf(out, out_len, "daily grade limit reached (%ld)", cap); return 6; }

    FILE *f = fopen(ledger, "a");
    if (!f) { snprintf(out, out_len, "cannot write chat ledger"); return 3; }
    fprintf(f, "GRADE|%ld|%d|%s|%s|%d|%ld|%ld|%ld\n", now, L.turns, L.last_concept, L.last_reply, grade, reward, punish, day);
    fclose(f);

    /* the new weight of the reply, after this grade */
    replay(ledger, day, &L, datadir);
    double w = weight_of(L.replies, L.nreplies, L.last_reply);
    snprintf(out, out_len, "OK grade %d for %s weight=%.4f", grade, L.last_reply, w);
    return 0;
}

int hai_chat_stats(const char *datadir, const char *ledger, char *out, size_t out_len) {
    static concept_t cs[MAXC];
    int nc = load_concepts(datadir, cs, MAXC);
    if (nc < 0) { snprintf(out, out_len, "setup missing under %s", datadir); return 2; }
    ledger_t L; if (replay(ledger, 0, &L, datadir) != 0) { snprintf(out, out_len, "seed refers to an unknown concept"); return 2; }
    out[0] = 0;
    char line[256];
    for (int c = 0; c < nc; c++) {
        const count_t *k = NULL;
        for (int i = 0; i < L.nconcepts; i++) if (strcmp(L.concepts[i].id, cs[c].id) == 0) k = &L.concepts[i];
        double r = k ? k->r : 0, p = k ? k->p : 0;
        snprintf(line, sizeof line, "concept %.60s reward=%.0f punish=%.0f weight=%.4f\n", cs[c].id, r, p, (r + 1.0) / (r + p + 2.0));
        strncat(out, line, out_len - strlen(out) - 1);
    }
    return 0;
}

int hai_chat_state(const char *ledger, char *out, size_t out_len) {
    ledger_t L; replay(ledger, 0, &L, NULL);
    snprintf(out, out_len, "state=%s name=%s", L.state, L.name);
    return 0;
}

/* Calibration: does a stated confidence match how often the reply was graded good?
 * Joins each GRADE row to its TURN row by turn number and reads the confidence the turn stored (9th field).
 * Bins of width calib_bin_width (RULE row). A grade counts as good when grade >= good_min_grade (RULE row).
 * ECE = sum over bins of (n_bin / N) * |good rate in bin - mean stated confidence in bin| (0 = perfectly calibrated).
 * Output: "BIN lo=L hi=H n=N good=G rate=R mean_conf=C" per non-empty bin, then "ECE=E graded=N". */
#define MAXT 4096
#define MAXB 101
int hai_chat_calibration(const char *datadir, const char *ledger, char *out, size_t out_len) {
    long width = rule_long(datadir, "calib_bin_width", 0);
    if (width <= 0 || width > 100) { snprintf(out, out_len, "setup missing or bad rule calib_bin_width"); return 2; }
    long good_min = rule_long(datadir, "good_min_grade", -1);
    if (!rule_found) { snprintf(out, out_len, "setup missing rule good_min_grade"); return 2; }
    static int conf[MAXT]; for (int i = 0; i < MAXT; i++) conf[i] = -1;
    int turns = 0;
    static int bn[MAXB], bg[MAXB]; static double bsum[MAXB];
    memset(bn, 0, sizeof bn); memset(bg, 0, sizeof bg); memset(bsum, 0, sizeof bsum);
    FILE *f = fopen(ledger, "r");
    if (f) {
        char line[LINE];
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "TURN|", 5) == 0) {
                char *fld[10]; int nf = split_keep(line, fld, 10);
                if (nf < 9) continue;                       /* 8-field rows from before confidence carry none */
                if (turns < MAXT) conf[turns] = atoi(fld[8]);
                turns++;
            } else if (strncmp(line, "GRADE|", 6) == 0) {
                char *fld[9]; int nf = split_keep(line, fld, 9);
                if (nf < 9) continue;
                int t = atoi(fld[2]), g = atoi(fld[5]);
                if (t < 1 || t > MAXT || conf[t - 1] < 0) continue;
                int c = conf[t - 1];
                int b = c / (int)width; if (b >= MAXB) b = MAXB - 1;
                bn[b]++; bsum[b] += c; if (g >= good_min) bg[b]++;
            }
        }
        fclose(f);
    }
    int total = 0; for (int b = 0; b < MAXB; b++) total += bn[b];
    double ece = 0;
    char line[160]; out[0] = 0;
    for (int b = 0; b < MAXB; b++) {
        if (bn[b] == 0) continue;
        int lo = b * (int)width, hi = lo + (int)width - 1; if (hi > 100) hi = 100;
        double rate = (double)bg[b] / bn[b], meanc = bsum[b] / bn[b] / 100.0;
        ece += ((double)bn[b] / total) * (rate > meanc ? rate - meanc : meanc - rate);
        snprintf(line, sizeof line, "BIN lo=%d hi=%d n=%d good=%d rate=%.4f mean_conf=%.4f\n", lo, hi, bn[b], bg[b], rate, meanc);
        strncat(out, line, out_len - strlen(out) - 1);
    }
    snprintf(line, sizeof line, "ECE=%.4f graded=%d\n", ece, total);
    strncat(out, line, out_len - strlen(out) - 1);
    return 0;
}

/* Mark a word as deserving more attention ("high") or back to normal. Appends MARK|unix|word|level. 0 ok, 2 setup, 4 bad word or level. */
int hai_chat_mark(const char *datadir, const char *ledger, const char *word, const char *level, long now, char *out, size_t out_len) {
    (void)datadir;
    if (!word || !word[0] || (strcmp(level, "high") != 0 && strcmp(level, "normal") != 0)) { snprintf(out, out_len, "usage: /mark <word> [high|normal]"); return 4; }
    char w[64]; int k = 0;
    for (const char *p = word; *p && k < 63; p++) { if (!isalnum((unsigned char)*p)) { snprintf(out, out_len, "a marked word is letters and digits only"); return 4; } w[k++] = (char)tolower((unsigned char)*p); }
    w[k] = 0;
    FILE *f = fopen(ledger, "a"); if (!f) { snprintf(out, out_len, "cannot write chat ledger"); return 3; }
    fprintf(f, "MARK|%ld|%s|%s\n", now, w, level);
    fclose(f);
    snprintf(out, out_len, "OK marked %s %s", w, level);
    return 0;
}

static int clean_word(const char *in, char *w, size_t cap) {
    size_t k = 0;
    if (!in || !in[0]) return 0;
    for (const char *p = in; *p && k + 1 < cap; p++) { if (!isalnum((unsigned char)*p)) return 0; w[k++] = (char)tolower((unsigned char)*p); }
    w[k] = 0; return k > 0;
}
static void clean_text(const char *in, char *t, size_t cap) {
    snprintf(t, cap, "%s", in ? in : "");
    for (char *p = t; *p; p++) if (*p == '|' || *p == '\n' || *p == '\r') *p = ' ';
}
static void said_row(FILE *f, long now, int turns, const char *text) {
    char said[512]; snprintf(said, sizeof said, "%s", text);
    for (char *p = said; *p; p++) if (*p == '|' || *p == '\n') *p = '/';
    fprintf(f, "SAID|%ld|%d|%s\n", now, turns, said);
}

/* The teaching levers. verb: define | alias | say | forget | pack. Every lever appends rows; nothing else changes state.
 * define word meaning | alias word concept | say word text | forget word | pack name (arg1 = name, reads <datadir>/packs/<name>.pdl).
 * 0 ok, 2 setup, 3 write failed, 4 bad input. */
int hai_chat_cmd(const char *datadir, const char *ledger, const char *verb, const char *arg1, const char *arg2, long now, char *out, size_t out_len) {
    char w[64], t[220];
    ledger_t *L = calloc(1, sizeof *L); if (!L) { snprintf(out, out_len, "out of memory"); return 2; }
    replay(ledger, 0, L, datadir);
    int turns = L->turns; free(L);
    FILE *f;
    if (strcmp(verb, "pack") == 0) {
        char name[64], path[1100], line[LINE]; int rows = 0;
        if (!clean_word(arg1, name, sizeof name)) { snprintf(out, out_len, "usage: /pack <name>"); return 4; }
        snprintf(path, sizeof path, "%s/packs/%s.pdl", datadir, name);
        FILE *pf = fopen(path, "r"); if (!pf) { snprintf(out, out_len, "no pack called %s", name); return 4; }
        f = fopen(ledger, "a"); if (!f) { fclose(pf); snprintf(out, out_len, "cannot write chat ledger"); return 3; }
        fprintf(f, "PACK|%ld|%s\n", now, name);
        while (fgets(line, sizeof line, pf)) {
            if (strncmp(line, "PLAN", 4) == 0 && (line[4] == ' ' || line[4] == '|')) {      /* PLAN | name | steps: a starter plan, validated like one typed in chat */
                char *pf2[4]; int pn = split_keep(line, pf2, 4); char perr[240], pnm[64];
                if (pn >= 3 && plan_name_ok(pf2[1], pnm, sizeof pnm) && plan_validate(pf2[2], perr, sizeof perr) > 0) { fprintf(f, "PLANDEF|%ld|%s|%.1000s|pack:%s\n", now, pnm, pf2[2], name); rows++; }
                continue;
            }
            if (strncmp(line, "DEFINE", 6) != 0 && strncmp(line, "ALIAS", 5) != 0 && strncmp(line, "SAY", 3) != 0) continue;
            char *fld[4]; int nf = split_keep(line, fld, 4); if (nf < 3 || !clean_word(fld[1], w, sizeof w)) continue;
            clean_text(fld[2], t, sizeof t);
            fprintf(f, "%s|%ld|%s|%s|pack:%s\n", fld[0], now, w, t, name); rows++;
        }
        fclose(pf);
        char msg[160]; snprintf(msg, sizeof msg, "Loaded the %s pack: %d things taught.", name, rows);
        said_row(f, now, turns, msg); fclose(f);
        snprintf(out, out_len, "%s", msg); return 0;
    }
    if (!clean_word(arg1, w, sizeof w)) { snprintf(out, out_len, "a word is letters and digits only"); return 4; }
    char msg[600];
    if (strcmp(verb, "define") == 0 || strcmp(verb, "say") == 0) {
        clean_text(arg2, t, sizeof t); if (!t[0]) { snprintf(out, out_len, "usage: /%s <word> = <text>", strcmp(verb, "define") == 0 ? "teach" : "say"); return 4; }
        f = fopen(ledger, "a"); if (!f) { snprintf(out, out_len, "cannot write chat ledger"); return 3; }
        fprintf(f, "%s|%ld|%s|%s|you\n", strcmp(verb, "define") == 0 ? "DEFINE" : "SAY", now, w, t);
        if (strcmp(verb, "define") == 0) snprintf(msg, sizeof msg, "Thank you. I will remember what you said about \"%s\": %s", w, t);
        else snprintf(msg, sizeof msg, "OK. When you mention \"%s\" I will say: %s", w, t);
    } else if (strcmp(verb, "alias") == 0) {
        char cid[64]; static concept_t cs[MAXC]; int nc = load_concepts(datadir, cs, MAXC), ok = 0;
        if (!clean_word(arg2, cid, sizeof cid) || nc < 0) { snprintf(out, out_len, "usage: /alias <word> = <concept>"); return 4; }
        for (int i = 0; i < nc; i++) if (strcmp(cs[i].id, cid) == 0) ok = 1;
        if (!ok) { char list[400] = ""; size_t off = 0; for (int i = 0; i < nc && off + 70 < sizeof list; i++) off += (size_t)snprintf(list + off, sizeof list - off, "%s%s", cs[i].id, i + 1 < nc ? ", " : ""); snprintf(out, out_len, "I know these meanings to alias to: %s", list); return 4; }
        f = fopen(ledger, "a"); if (!f) { snprintf(out, out_len, "cannot write chat ledger"); return 3; }
        fprintf(f, "ALIAS|%ld|%s|%s|you\n", now, w, cid);
        snprintf(msg, sizeof msg, "OK. \"%s\" now means the same as %s to me.", w, cid);
    } else if (strcmp(verb, "forget") == 0) {
        f = fopen(ledger, "a"); if (!f) { snprintf(out, out_len, "cannot write chat ledger"); return 3; }
        fprintf(f, "FORGET|%ld|%s\n", now, w);
        snprintf(msg, sizeof msg, "OK. I forgot everything you taught me about \"%s\".", w);
    } else if (strcmp(verb, "act") == 0) {
        /* /act word = action id: bind a word to an id of the allow-list (actions/<name>.pdl). An id that is not listed is refused and NOTHING is written. hai then PROPOSES the command; it never runs it. */
        char aid[96]; size_t k = 0; int okc = arg2 && arg2[0];
        for (const char *p = arg2; okc && *p; p++) { if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '_' || *p == '-') || k + 1 >= sizeof aid) okc = 0; else aid[k++] = *p; }
        aid[k] = 0; if (!okc || !k) { snprintf(out, out_len, "usage: /act <word> = <action id>"); return 4; }
        char list[400];
        if (!act_lookup(datadir, aid, NULL, 0, list, sizeof list)) { snprintf(out, out_len, "I only know these actions: %s", list[0] ? list : "(none yet)"); return 4; }
        f = fopen(ledger, "a"); if (!f) { snprintf(out, out_len, "cannot write chat ledger"); return 3; }
        fprintf(f, "ACT|%ld|%s|%s|you\n", now, w, aid);
        snprintf(msg, sizeof msg, "OK. When you say \"%s\" I will propose the command for %s (I never run it myself).", w, aid);
    } else { snprintf(out, out_len, "unknown lever %s", verb); return 4; }
    said_row(f, now, turns, msg); fclose(f);
    snprintf(out, out_len, "%s", msg);
    return 0;
}

/* The bank: everything this agent knows, one line per item, for the window's Bank view and for tutorial dumps.
 *   CONCEPT|id|keywords|reply id|trust   TAUGHT|word|meaning|marked 0/1|trust   ALIAS|word|concept   SAY|word|text
 * Replayed from the ledger (the same replay as every turn), so it is exactly what the next reply will use. 0 ok, 2 setup. */
int hai_chat_bank(const char *datadir, const char *ledger, char *out, size_t out_len) {
    static concept_t cs[MAXC]; static ledger_t L;
    int nc = load_concepts(datadir, cs, MAXC);
    if (nc < 0) { snprintf(out, out_len, "setup missing under %s", datadir); return 2; }
    if (replay(ledger, 0, &L, datadir) != 0) { snprintf(out, out_len, "seed refers to an unknown concept"); return 2; }
    size_t off = 0; out[0] = 0;
    #define EMIT(...) do { if (off < out_len) off += (size_t)snprintf(out + off, out_len - off, __VA_ARGS__); } while (0)
    for (int c = 0; c < nc; c++) {
        char kw[300] = ""; for (int w = 0; w < cs[c].nw; w++) { strncat(kw, cs[c].words[w], sizeof kw - strlen(kw) - 2); if (w + 1 < cs[c].nw) strncat(kw, ",", sizeof kw - strlen(kw) - 1); }
        EMIT("CONCEPT|%s|%s|%s|%.2f\n", cs[c].id, kw, cs[c].reply, weight_of(L.concepts, L.nconcepts, cs[c].id));
    }
    for (int i = 0; i < L.ntaught; i++) {
        int mk = 0; for (int m = 0; m < L.nmarked; m++) if (strcmp(L.marked[m], L.taught[i].word) == 0) mk = 1;
        char key[96]; snprintf(key, sizeof key, "taught:%s", L.taught[i].word);
        EMIT("TAUGHT|%s|%s|%d|%.2f\n", L.taught[i].word, L.taught[i].meaning, mk, weight_of(L.concepts, L.nconcepts, key));
    }
    for (int i = 0; i < L.nalias; i++) EMIT("ALIAS|%s|%s\n", L.alias[i].word, L.alias[i].concept);
    for (int i = 0; i < L.nsay; i++) EMIT("SAY|%s|%s\n", L.say[i].word, L.say[i].text);
    #undef EMIT
    return 0;
}

int hai_chat_viz(const char *datadir, const char *ledger, char *out, size_t out_len) {
    static concept_t cs[MAXC]; static ledger_t L;
    int nc = load_concepts(datadir, cs, MAXC);
    if (nc < 0) { snprintf(out, out_len, "setup missing under %s", datadir); return 2; }
    memset(&L, 0, sizeof L); snprintf(L.state, sizeof L.state, "start"); L.last_graded_turn = -1;
    if (apply_seeds(datadir, &L) != 0) { snprintf(out, out_len, "seed refers to an unknown concept"); return 2; }
    size_t off = 0; out[0] = 0;
    #define VEMIT(...) do { if (off < out_len) off += (size_t)snprintf(out + off, out_len - off, __VA_ARGS__); } while (0)
    FILE *f = fopen(ledger, "r");
    if (f) {
        char line[LINE], copy[LINE];
        while (fgets(line, sizeof line, f)) {
            int is_turn = strncmp(line, "TURN|", 5) == 0; char cpt[64] = ""; int conf = 0;
            if (is_turn) { snprintf(copy, sizeof copy, "%s", line); char *fld[9]; int nf = split_keep(copy, fld, 9); if (nf >= 8) { snprintf(cpt, sizeof cpt, "%s", fld[3]); conf = nf >= 9 ? atoi(fld[8]) : 0; } else is_turn = 0; }
            replay_line(&L, line, 0);
            if (is_turn) { VEMIT("CONF|%d|%d|%s\n", L.turns, conf, cpt); VEMIT("KNOW|%d|%d|%d|%d|%d\n", L.turns, L.ntaught, L.nalias, L.nsay, L.nmarked); }
        }
        fclose(f);
    }
    for (int c = 0; c < nc; c++) {
        double r = 0, p = 0; for (int i = 0; i < L.nconcepts; i++) if (strcmp(L.concepts[i].id, cs[c].id) == 0) { r = L.concepts[i].r; p = L.concepts[i].p; }
        VEMIT("TRUST|%s|%.2f|%.0f|%.0f\n", cs[c].id, weight_of(L.concepts, L.nconcepts, cs[c].id), r, p);
    }
    for (int i = 0; i < L.ntaught; i++) {
        char key[96]; snprintf(key, sizeof key, "taught:%s", L.taught[i].word); double r = 0, p = 0;
        for (int k = 0; k < L.nconcepts; k++) if (strcmp(L.concepts[k].id, key) == 0) { r = L.concepts[k].r; p = L.concepts[k].p; }
        VEMIT("TRUST|%s|%.2f|%.0f|%.0f\n", key, weight_of(L.concepts, L.nconcepts, key), r, p);
    }
    {   /* calibration bins, from the same function the calib verb uses */
        static char cal[8192];
        if (hai_chat_calibration(datadir, ledger, cal, sizeof cal) == 0) {
            for (char *ln = strtok(cal, "\n"); ln; ln = strtok(NULL, "\n")) {
                int lo, hi, n, good; double rate, mc;
                if (sscanf(ln, "BIN lo=%d hi=%d n=%d good=%d rate=%lf mean_conf=%lf", &lo, &hi, &n, &good, &rate, &mc) == 6) VEMIT("CAL|%d|%d|%d|%d|%.4f|%.4f\n", lo, hi, n, good, rate, mc);
            }
        }
    }
    #undef VEMIT
    return 0;
}

int hai_chat_detail(const char *datadir, const char *ledger, const char *item, char *out, size_t out_len) {
    static concept_t cs[MAXC]; static ledger_t L; static char body[32768];
    int nc = load_concepts(datadir, cs, MAXC);
    if (nc < 0) { snprintf(out, out_len, "setup missing under %s", datadir); return 2; }
    char key[96] = ""; int is_concept = 0;
    if (item && strncmp(item, "concept:", 8) == 0) { snprintf(key, sizeof key, "%s", item + 8); is_concept = 1; }
    else if (item && strncmp(item, "taught:", 7) == 0) snprintf(key, sizeof key, "%s", item);
    else { snprintf(out, out_len, "no such item"); return 4; }
    memset(&L, 0, sizeof L); snprintf(L.state, sizeof L.state, "start"); L.last_graded_turn = -1;
    if (apply_seeds(datadir, &L) != 0) { snprintf(out, out_len, "seed refers to an unknown concept"); return 2; }
    size_t off = 0; body[0] = 0; int uses = 0, grades = 0;
    #define DEMIT(...) do { if (off < sizeof body) off += (size_t)snprintf(body + off, sizeof body - off, __VA_ARGS__); } while (0)
    FILE *f = fopen(ledger, "r");
    if (f) {
        char line[LINE], copy[LINE];
        while (fgets(line, sizeof line, f)) {
            int kind = 0; char inp[96] = "", cpt[96] = ""; int conf = 0, gturn = 0, gval = 0; char gcon[96] = "";
            if (strncmp(line, "TURN|", 5) == 0) { snprintf(copy, sizeof copy, "%s", line); char *fld[9]; int nf = split_keep(copy, fld, 9); if (nf >= 8) { kind = 1; snprintf(inp, sizeof inp, "%.60s", fld[2]); snprintf(cpt, sizeof cpt, "%s", fld[3]); conf = nf >= 9 ? atoi(fld[8]) : 0; } }
            else if (strncmp(line, "GRADE|", 6) == 0) { snprintf(copy, sizeof copy, "%s", line); char *fld[9]; int nf = split_keep(copy, fld, 9); if (nf >= 9) { kind = 2; gturn = atoi(fld[2]); snprintf(gcon, sizeof gcon, "%s", fld[3]); gval = atoi(fld[5]); } }
            replay_line(&L, line, 0);
            if (kind == 1 && strcmp(cpt, key) == 0) { DEMIT("USE|%d|%d|%s\n", L.turns, conf, inp); uses++; }
            if (kind == 2 && strcmp(gcon, key) == 0) { grades++; DEMIT("HIST|%d|%d|%d|%.2f\n", grades, gturn, gval, weight_of(L.concepts, L.nconcepts, key)); }
        }
        fclose(f);
    }
    #undef DEMIT
    double r = 0, p = 0; for (int i = 0; i < L.nconcepts; i++) if (strcmp(L.concepts[i].id, key) == 0) { r = L.concepts[i].r; p = L.concepts[i].p; }
    char head[1600] = "";
    if (is_concept) {
        int ci = -1; for (int c = 0; c < nc; c++) if (strcmp(cs[c].id, key) == 0) ci = c;
        if (ci < 0) { snprintf(out, out_len, "no such item"); return 4; }
        char kw[400] = ""; for (int w = 0; w < cs[ci].nw; w++) { strncat(kw, cs[ci].words[w], sizeof kw - strlen(kw) - 2); if (w + 1 < cs[ci].nw) strncat(kw, ",", sizeof kw - strlen(kw) - 1); }
        size_t o2 = (size_t)snprintf(head, sizeof head, "ITEM|concept|%s|%s|%s|%.2f\n", key, kw, cs[ci].reply, weight_of(L.concepts, L.nconcepts, key));
        for (int a = 0; a < L.nalias && o2 < sizeof head - 100; a++) if (strcmp(L.alias[a].concept, key) == 0) o2 += (size_t)snprintf(head + o2, sizeof head - o2, "ALIAS|%s\n", L.alias[a].word);
    } else {
        const char *w = key + 7; int ti = -1; for (int i = 0; i < L.ntaught; i++) if (strcmp(L.taught[i].word, w) == 0) ti = i;
        if (ti < 0) { snprintf(out, out_len, "no such item"); return 4; }
        int mk = 0; for (int m = 0; m < L.nmarked; m++) if (strcmp(L.marked[m], w) == 0) mk = 1;
        size_t o2 = (size_t)snprintf(head, sizeof head, "ITEM|taught|%s|%s|%d|%.2f\n", w, L.taught[ti].meaning, mk, weight_of(L.concepts, L.nconcepts, key));
        for (int k = 0; k < L.nsay; k++) if (strcmp(L.say[k].word, w) == 0) o2 += (size_t)snprintf(head + o2, sizeof head - o2, "SAY|%s\n", L.say[k].text);
    }
    snprintf(out, out_len, "%s%sSUM|%d|%d|%.0f|%.0f\n", head, body, uses, grades, r, p);
    return 0;
}
