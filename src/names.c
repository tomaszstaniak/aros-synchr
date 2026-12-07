#include "names.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#ifdef __AROS__
#include <proto/dos.h>
#endif

struct charset {
    const char *names[4];
    unsigned short high[128]; /* code point of byte 0x80 + i; 0: none */
};

static const struct charset sets[] = {
#include "charsets.inc"
};

static const struct charset *current; /* NULL: UTF-8, nothing converted */
static char current_name[40] = "UTF-8";

static int same_name(const char *a, const char *b)
{
    for (;;) {
        while (*a == '-' || *a == '_' || *a == ' ')
            a++;
        while (*b == '-' || *b == '_' || *b == ' ')
            b++;
        if (!*a || !*b)
            return !*a && !*b;
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
}

int names_set_charset(const char *name)
{
    if (same_name(name, "UTF-8")) {
        current = NULL;
        strcpy(current_name, "UTF-8");
        return 0;
    }
    for (size_t i = 0; i < sizeof sets / sizeof *sets; i++)
        for (int k = 0; sets[i].names[k]; k++)
            if (same_name(name, sets[i].names[k])) {
                current = &sets[i];
                strncpy(current_name, sets[i].names[0], sizeof current_name - 1);
                return 0;
            }
    return -1;
}

const char *names_charset(void) { return current_name; }

void names_init_system(void)
{
#ifdef __AROS__
    char buf[64];
    LONG n = GetVar((CONST_STRPTR) "CHARSET", (STRPTR)buf, sizeof buf, 0);
    if (n > 0) {
        buf[sizeof buf - 1] = 0;
        char *e = buf + strlen(buf);
        while (e > buf && (e[-1] == '\n' || e[-1] == ' '))
            *--e = 0;
        if (names_set_charset(buf) == 0)
            return;
    }
    names_set_charset("ISO-8859-1");
#else
    names_set_charset("UTF-8");
#endif
}

long names_utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    long cp;
    int more;
    if (p[0] < 0x80) {
        cp = p[0];
        more = 0;
    } else if ((p[0] & 0xE0) == 0xC0) {
        cp = p[0] & 0x1F;
        more = 1;
    } else if ((p[0] & 0xF0) == 0xE0) {
        cp = p[0] & 0x0F;
        more = 2;
    } else if ((p[0] & 0xF8) == 0xF0) {
        cp = p[0] & 0x07;
        more = 3;
    } else {
        return -1;
    }
    for (int i = 1; i <= more; i++) {
        if ((p[i] & 0xC0) != 0x80)
            return -1;
        cp = (cp << 6) | (p[i] & 0x3F);
    }
    static const long min[] = { 0, 0x80, 0x800, 0x10000 };
    if (cp < min[more] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        return -1;
    *pp += 1 + more;
    return cp;
}

int names_utf8_valid(const char *s, size_t n)
{
    const char *end = s + n;
    while (s < end) {
        if (!*s)
            return 0;
        if (names_utf8_next(&s) < 0 || s > end)
            return 0;
    }
    return 1;
}

static size_t put_utf8(char *o, long cp)
{
    if (cp < 0x80) {
        o[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        o[0] = (char)(0xC0 | (cp >> 6));
        o[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | (cp >> 12));
        o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (cp >> 18));
    o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

char *names_to_disk(const char *utf8)
{
    size_t n = strlen(utf8);
    if (!current)
        return names_utf8_valid(utf8, n) ? strdup(utf8) : NULL;
    char *o = malloc(n + 1), *q = o;
    if (!o)
        return NULL;
    for (const char *p = utf8; *p;) {
        long cp = names_utf8_next(&p);
        if (cp < 0)
            goto bad;
        if (cp < 0x80) {
            *q++ = (char)cp;
            continue;
        }
        int i;
        for (i = 0; i < 128 && current->high[i] != cp; i++)
            ;
        if (i == 128)
            goto bad;
        *q++ = (char)(0x80 + i);
    }
    *q = 0;
    return o;
bad:
    free(o);
    return NULL;
}

char *names_from_disk(const char *bytes)
{
    size_t n = strlen(bytes);
    if (!current)
        return names_utf8_valid(bytes, n) ? strdup(bytes) : NULL;
    char *o = malloc(n * 3 + 1), *q = o;
    if (!o)
        return NULL;
    for (const unsigned char *p = (const unsigned char *)bytes; *p; p++) {
        long cp = *p < 0x80 ? *p : current->high[*p - 0x80];
        if (!cp) {
            free(o);
            return NULL;
        }
        q += put_utf8(q, cp);
    }
    *q = 0;
    return o;
}

long names_fold_cp(long c)
{
    if (c >= 'A' && c <= 'Z')
        return c + 32;
    if (c < 0xC0)
        return c;
    if (c <= 0xDE)
        return c == 0xD7 ? c : c + 32;
    if (c >= 0x100 && c <= 0x137)
        return c | 1;
    if (c >= 0x139 && c <= 0x148)
        return (c & 1) ? c + 1 : c;
    if (c >= 0x14A && c <= 0x177)
        return c | 1;
    if (c == 0x178)
        return 0xFF;
    if (c >= 0x179 && c <= 0x17E)
        return (c & 1) ? c + 1 : c;
    if (c == 0x386)
        return 0x3AC;
    if (c >= 0x388 && c <= 0x38A)
        return c + 37;
    if (c == 0x38C)
        return 0x3CC;
    if (c == 0x38E || c == 0x38F)
        return c + 63;
    if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2)
        return c + 32;
    if (c >= 0x400 && c <= 0x40F)
        return c + 80;
    if (c >= 0x410 && c <= 0x42F)
        return c + 32;
    return c;
}

char *names_fold(const char *utf8)
{
    size_t n = strlen(utf8);
    char *o = malloc(n * 2 + 1), *q = o;
    if (!o)
        return NULL;
    for (const char *p = utf8; *p;) {
        long cp = names_utf8_next(&p);
        if (cp < 0) {
            free(o);
            return NULL;
        }
        q += put_utf8(q, names_fold_cp(cp));
    }
    *q = 0;
    return o;
}
