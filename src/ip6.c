#include "ip6.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* IPv6 text without the system's inet_pton/inet_ntop (not plain C calls
 * on every AROS): eight groups of hex digits, one "::" for a run of zero
 * groups, an IPv4 tail not accepted; an optional "%N" (numeric interface
 * index) for a link-local address. */
int ip6_parse(const char *text, unsigned char out[16], unsigned *scope)
{
    unsigned short g[8];
    int n = 0, gap = -1;
    const char *p = text;
    *scope = 0;
    if (p[0] == ':' && p[1] == ':') {
        gap = 0;
        p += 2;
    }
    while (*p && *p != '%') {
        if (n == 8)
            return -1;
        unsigned v = 0;
        int digits = 0;
        while (digits < 4 && ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))) {
            v = v * 16 + (unsigned)(*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10);
            p++;
            digits++;
        }
        if (!digits)
            return -1;
        g[n++] = (unsigned short)v;
        if (*p == ':') {
            p++;
            if (*p == ':') {
                if (gap >= 0)
                    return -1;
                gap = n;
                p++;
            } else if (!*p || *p == '%') {
                return -1;
            }
        } else if (*p && *p != '%') {
            return -1;
        }
    }
    if (*p == '%') {
        char *e;
        long sc = strtol(p + 1, &e, 10);
        if (!p[1] || *e || sc < 0)
            return -1;
        *scope = (unsigned)sc;
    }
    if (gap < 0 ? n != 8 : n > 7)
        return -1;
    unsigned short full[8] = { 0 };
    if (gap < 0) {
        memcpy(full, g, sizeof full);
    } else {
        for (int i = 0; i < gap; i++)
            full[i] = g[i];
        for (int i = gap; i < n; i++)
            full[8 - (n - i)] = g[i];
    }
    for (int i = 0; i < 8; i++) {
        out[2 * i] = (unsigned char)(full[i] >> 8);
        out[2 * i + 1] = (unsigned char)full[i];
    }
    return 0;
}

void ip6_text(const unsigned char a[16], unsigned scope, char out[IP6_TEXT])
{
    unsigned short g[8];
    for (int i = 0; i < 8; i++)
        g[i] = (unsigned short)((a[2 * i] << 8) | a[2 * i + 1]);
    int best = -1, blen = 0;
    for (int i = 0; i < 8;) {
        int j = i;
        while (j < 8 && g[j] == 0)
            j++;
        if (j - i > blen && j - i >= 2) {
            best = i;
            blen = j - i;
        }
        i = j > i ? j : i + 1;
    }
    size_t o = 0;
    for (int i = 0; i < 8; i++) {
        if (i == best) {
            o += (size_t)snprintf(out + o, IP6_TEXT - o, "::");
            i += blen - 1;
            continue;
        }
        o += (size_t)snprintf(out + o, IP6_TEXT - o, "%s%x", o && out[o - 1] != ':' ? ":" : "", g[i]);
    }
    if (scope && o < IP6_TEXT)
        snprintf(out + o, IP6_TEXT - o, "%%%u", scope);
}

int ip6_is_text(const char *text)
{
    unsigned char a[16];
    unsigned sc;
    return ip6_parse(text, a, &sc) == 0;
}
