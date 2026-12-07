#include "ignore.h"

#include "names.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define IGN_FILE ".stignore"
#define IGN_MAX_BYTES (256 * 1024)

struct pat {
    char *glob;   /* folded when ci */
    int negate, ci, anchored;
};

struct ign {
    struct pat *p;
    size_t n, cap;
    size_t skipped;
    char problem[160];
    int negations;
    int present;
    int64_t size, mtime;
};

#ifdef __AROS__
#define ALWAYS_CI 1
#else
#define ALWAYS_CI 0
#endif

/* ---- glob ---- */

/* One class "[...]" at p (just after '['): 1 matched, 0 not, -1 when
 * the class is not closed (then '[' is an ordinary character). *end is
 * set past ']'. */
static int class_match(const char *p, long c, const char **end)
{
    int neg = 0, hit = 0, first = 1;
    if (*p == '!' || *p == '^') {
        neg = 1;
        p++;
    }
    while (*p && (*p != ']' || first)) {
        first = 0;
        long lo;
        if (*p == '\\' && p[1])
            p++;
        if ((lo = names_utf8_next(&p)) < 0)
            return -1;
        long hi = lo;
        if (*p == '-' && p[1] && p[1] != ']') {
            p++;
            if (*p == '\\' && p[1])
                p++;
            if ((hi = names_utf8_next(&p)) < 0)
                return -1;
        }
        if (c >= lo && c <= hi)
            hit = 1;
    }
    if (*p != ']')
        return -1;
    *end = p + 1;
    return hit != neg;
}

static int glob(const char *p, const char *s)
{
    while (*p) {
        if (p[0] == '*' && p[1] == '*') {
            while (*p == '*')
                p++;
            for (;;) {
                if (glob(p, s))
                    return 1;
                if (!*s)
                    return 0;
                names_utf8_next(&s) < 0 ? (void)s++ : (void)0;
            }
        }
        if (*p == '*') {
            p++;
            for (;;) {
                if (glob(p, s))
                    return 1;
                if (!*s || *s == '/')
                    return 0;
                if (names_utf8_next(&s) < 0)
                    return 0;
            }
        }
        if (!*s)
            return 0;
        if (*p == '?') {
            if (*s == '/')
                return 0;
            p++;
            if (names_utf8_next(&s) < 0)
                return 0;
            continue;
        }
        const char *ss = s;
        long c = names_utf8_next(&ss);
        if (c < 0)
            return 0;
        if (*p == '[') {
            const char *e;
            int r = c == '/' ? 0 : class_match(p + 1, c, &e);
            if (r >= 0 && c != '/') {
                if (!r)
                    return 0;
                p = e;
                s = ss;
                continue;
            }
            if (c == '/')
                return 0;
        }
        if (*p == '\\' && p[1])
            p++;
        long pc = names_utf8_next(&p);
        if (pc < 0 || pc != c)
            return 0;
        s = ss;
    }
    return *s == 0;
}

/* Does the pattern match name itself (not its parents)? */
static int match_here(const struct pat *x, const char *name)
{
    if (glob(x->glob, name))
        return 1;
    if (x->anchored)
        return 0;
    for (const char *c = name; *c; c++)
        if (*c == '/' && glob(x->glob, c + 1))
            return 1;
    return 0;
}

/* ---- loading ---- */

static void problem(ign *g, int line, const char *what)
{
    g->skipped++;
    if (!g->problem[0])
        snprintf(g->problem, sizeof g->problem, "line %d: %s", line, what);
}

static int add(ign *g, const char *line, size_t len, int lineno)
{
    char *t = malloc(len + 1);
    if (!t)
        return -1;
    memcpy(t, line, len);
    t[len] = 0;
    struct pat x;
    memset(&x, 0, sizeof x);
    x.ci = ALWAYS_CI;
    char *s = t;
    for (;;) {
        if (*s == '!') {
            x.negate = 1;
            s++;
        } else if (strncmp(s, "(?i)", 4) == 0) {
            x.ci = 1;
            s += 4;
        } else if (strncmp(s, "(?d)", 4) == 0) {
            s += 4;
        } else {
            break;
        }
    }
    if (*s == '/') {
        x.anchored = 1;
        while (*s == '/')
            s++;
    }
    size_t n = strlen(s);
    while (n > 0 && s[n - 1] == '/')
        s[--n] = 0;
    if (!*s) {
        free(t);
        problem(g, lineno, "empty pattern");
        return 0;
    }
    x.glob = x.ci ? names_fold(s) : strdup(s);
    free(t);
    if (!x.glob)
        return -1;
    if (g->n == g->cap) {
        size_t cap = g->cap ? g->cap * 2 : 16;
        struct pat *np = realloc(g->p, cap * sizeof *np);
        if (!np) {
            free(x.glob);
            return -1;
        }
        g->p = np;
        g->cap = cap;
    }
    g->p[g->n++] = x;
    if (x.negate)
        g->negations = 1;
    return 0;
}

ign *ign_parse(const char *text, size_t len)
{
    ign *g = calloc(1, sizeof *g);
    if (!g)
        return NULL;
    /* Not UTF-8: written in the system's set (an AROS editor). */
    char *conv = NULL;
    if (!names_utf8_valid(text, len)) {
        char *raw = malloc(len + 1);
        if (!raw) {
            free(g);
            return NULL;
        }
        memcpy(raw, text, len);
        raw[len] = 0;
        conv = names_from_disk(raw);
        free(raw);
        if (!conv) {
            problem(g, 0, "the file is neither UTF-8 nor in the system's character set");
            return g;
        }
        text = conv;
        len = strlen(conv);
    }
    int lineno = 0;
    const char *p = text, *end = text + len;
    while (p < end) {
        const char *e = memchr(p, '\n', (size_t)(end - p));
        if (!e)
            e = end;
        size_t n = (size_t)(e - p);
        lineno++;
        if (n && p[n - 1] == '\r')
            n--;
        if (lineno == 1 && n >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB
            && (unsigned char)p[2] == 0xBF) {
            p += 3;
            n -= 3;
        }
        if (n == 0 || (n >= 2 && p[0] == '/' && p[1] == '/')) {
            /* blank or comment */
        } else if (p[0] == '#') {
            if (n >= 8 && strncmp(p, "#include", 8) == 0)
                problem(g, lineno, "#include is not supported");
            /* other directives (#escape) are not needed here */
        } else if (memchr(p, 0, n)) {
            problem(g, lineno, "a zero byte in the line");
        } else if (add(g, p, n, lineno) != 0) {
            free(conv);
            ign_free(g);
            return NULL;
        }
        p = e < end ? e + 1 : end;
    }
    free(conv);
    return g;
}

ign *ign_load(const char *root)
{
    size_t rl = strlen(root);
    char *path = malloc(rl + sizeof IGN_FILE + 2);
    if (!path)
        return NULL;
    sprintf(path, "%s%s%s", root, (rl && root[rl - 1] != '/' && root[rl - 1] != ':') ? "/" : "", IGN_FILE);
    struct stat st;
    ign *g;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        free(path);
        return calloc(1, sizeof(ign));
    }
    FILE *f = fopen(path, "rb");
    free(path);
    char *buf = f ? malloc(IGN_MAX_BYTES + 1) : NULL;
    size_t n = buf ? fread(buf, 1, IGN_MAX_BYTES, f) : 0;
    if (f)
        fclose(f);
    if (!buf) {
        g = calloc(1, sizeof *g);
        if (g)
            problem(g, 0, "the file cannot be read");
    } else {
        g = ign_parse(buf, n);
        free(buf);
    }
    if (g) {
        g->present = 1;
        g->size = (int64_t)st.st_size;
        g->mtime = (int64_t)st.st_mtime;
    }
    return g;
}

int ign_changed(const ign *g, const char *root)
{
    size_t rl = strlen(root);
    char *path = malloc(rl + sizeof IGN_FILE + 2);
    if (!path)
        return 0;
    sprintf(path, "%s%s%s", root, (rl && root[rl - 1] != '/' && root[rl - 1] != ':') ? "/" : "", IGN_FILE);
    struct stat st;
    int here = stat(path, &st) == 0 && S_ISREG(st.st_mode);
    free(path);
    if (here != g->present)
        return 1;
    return here && ((int64_t)st.st_size != g->size || (int64_t)st.st_mtime != g->mtime);
}

void ign_free(ign *g)
{
    if (!g)
        return;
    for (size_t i = 0; i < g->n; i++)
        free(g->p[i].glob);
    free(g->p);
    free(g);
}

int ign_match(const ign *g, const char *name)
{
    if (!g || !g->n)
        return 0;
    char *folded = NULL;
    int r = 0;
    for (size_t i = 0; i < g->n; i++) {
        const struct pat *x = &g->p[i];
        const char *subject = name;
        if (x->ci) {
            if (!folded && !(folded = names_fold(name)))
                return 0;
            subject = folded;
        }
        /* The name itself, then each directory it is in. */
        char *cut = strdup(subject);
        if (!cut)
            break;
        int hit = 0;
        for (size_t k = strlen(cut);;) {
            cut[k] = 0;
            if (match_here(x, cut)) {
                hit = 1;
                break;
            }
            while (k > 0 && cut[k - 1] != '/')
                k--;
            if (k == 0)
                break;
            k--;
        }
        free(cut);
        if (hit) {
            r = !x->negate;
            break;
        }
    }
    free(folded);
    return r;
}

int ign_has_negations(const ign *g) { return g && g->negations; }
size_t ign_count(const ign *g) { return g ? g->n : 0; }
size_t ign_skipped(const ign *g) { return g ? g->skipped : 0; }
const char *ign_problem(const ign *g) { return g ? g->problem : ""; }
