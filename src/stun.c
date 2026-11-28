#include "stun.h"

#include <openssl/rand.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASK_SECONDS 60        /* between rounds of requests (keeps the router's mapping) */
#define ANSWER_SECONDS 3      /* to wait for the answers of one round */
#define RESOLVE_SECONDS 3600  /* server names looked up again */
#define MAX_SERVERS 2

struct server {
    char host[120];
    unsigned port;
    net_addr addr;
    net_ms resolved_at;
    int resolved;
    unsigned char tx[12];
    int answered;
    net_addr mapped;
};

struct stun {
    tls_quic_listener *l;
    tls_log_fn log;
    struct server sv[MAX_SERVERS];
    int nsv;
    net_ms next_at, deadline;
    int asking;
    char ext[NET_ADDR_TEXT];
    unsigned ext_port;
    int known, symmetric, changed, told;
};

void stun_request(unsigned char out[20], const unsigned char tx[12])
{
    out[0] = 0x00; /* Binding request */
    out[1] = 0x01;
    out[2] = out[3] = 0; /* no attributes */
    out[4] = 0x21;
    out[5] = 0x12;
    out[6] = 0xa4;
    out[7] = 0x42;
    memcpy(out + 8, tx, 12);
}

int stun_parse(const unsigned char *p, size_t n, const unsigned char tx[12], net_addr *mapped)
{
    if (n < 20 || p[0] != 0x01 || p[1] != 0x01 || memcmp(p + 8, tx, 12) != 0)
        return -1; /* not a Binding success answer to tx */
    size_t len = ((size_t)p[2] << 8) | p[3];
    if (20 + len > n)
        return -1;
    int got = -1;
    for (size_t o = 20; o + 4 <= 20 + len;) {
        unsigned type = ((unsigned)p[o] << 8) | p[o + 1];
        size_t alen = ((size_t)p[o + 2] << 8) | p[o + 3];
        const unsigned char *a = p + o + 4;
        if (o + 4 + alen > 20 + len)
            break;
        int xor = type == 0x0020;
        if ((xor || type == 0x0001) && alen >= 8 && (got < 0 || xor)) {
            net_addr m;
            memset(&m, 0, sizeof m);
            unsigned port = ((unsigned)a[2] << 8) | a[3];
            if (xor)
                port ^= 0x2112;
            m.port = port;
            if (a[1] == 0x01 && alen >= 8) {
                m.family = 4;
                memcpy(m.a, a + 4, 4);
                if (xor)
                    for (int i = 0; i < 4; i++)
                        m.a[i] ^= p[4 + i];
            } else if (a[1] == 0x02 && alen >= 20) {
                m.family = 6;
                memcpy(m.a, a + 4, 16);
                if (xor)
                    for (int i = 0; i < 16; i++)
                        m.a[i] ^= p[4 + i]; /* the cookie and the transaction ID */
            } else {
                m.family = 0;
            }
            if (m.family) {
                *mapped = m;
                got = 0;
            }
        }
        o += 4 + ((alen + 3) & ~(size_t)3);
    }
    return got;
}

static void on_datagram(void *ctx, const unsigned char *p, size_t n, const net_addr *from)
{
    stun *s = ctx;
    (void)from;
    for (int i = 0; i < s->nsv; i++) {
        net_addr m;
        if (!s->sv[i].answered && stun_parse(p, n, s->sv[i].tx, &m) == 0) {
            s->sv[i].answered = 1;
            s->sv[i].mapped = m;
        }
    }
}

static void servers_from(stun *s, const char *list)
{
    const char *p = list;
    while (*p && s->nsv < MAX_SERVERS) {
        size_t len = strcspn(p, ",");
        char one[140];
        if (len < sizeof one) {
            memcpy(one, p, len);
            one[len] = 0;
            char *colon = strrchr(one, ':');
            if (colon) {
                *colon = 0;
                long port = strtol(colon + 1, NULL, 10);
                if (port > 0 && port < 65536 && strlen(one) < sizeof s->sv[0].host) {
                    snprintf(s->sv[s->nsv].host, sizeof s->sv[0].host, "%s", one);
                    s->sv[s->nsv].port = (unsigned)port;
                    s->nsv++;
                }
            }
        }
        p += len;
        if (*p == ',')
            p++;
    }
}

stun *stun_new(tls_quic_listener *l, const char *servers, tls_log_fn log)
{
    stun *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->l = l;
    s->log = log;
#ifdef NET_TEST_HOOKS
    if (getenv("STPOC_STUN_SERVERS")) /* host tests: servers of their own on loopback */
        servers = getenv("STPOC_STUN_SERVERS");
#endif
    servers_from(s, servers ? servers : STUN_DEFAULT_SERVERS);
    s->next_at = net_now() + 2000; /* after the listener is up */
    tls_quic_set_stun(l, on_datagram, s);
    return s;
}

static void set_external(stun *s, const char *ip, unsigned port, int known, int symmetric)
{
    int same = s->known == known && s->symmetric == symmetric && strcmp(s->ext, ip) == 0 && s->ext_port == port;
    snprintf(s->ext, sizeof s->ext, "%s", ip);
    s->ext_port = port;
    s->known = known;
    s->symmetric = symmetric;
    if (!same) {
        s->changed = 1;
        if (known)
            s->log("stun: our QUIC address seen from outside is %s:%u", ip, port);
        else if (symmetric)
            s->log("stun: the router gives every destination another port (symmetric NAT); no QUIC address announced");
        else
            s->log("stun: no STUN server answered; no QUIC address from outside");
    }
}

static void evaluate(stun *s)
{
    net_addr first;
    int n = 0, differ = 0;
    for (int i = 0; i < s->nsv; i++) {
        if (!s->sv[i].answered || s->sv[i].mapped.family != 4)
            continue;
        if (n == 0)
            first = s->sv[i].mapped;
        else if (memcmp(first.a, s->sv[i].mapped.a, 4) != 0 || first.port != s->sv[i].mapped.port)
            differ = 1;
        n++;
    }
    if (n == 0) {
        set_external(s, "", 0, 0, 0);
        return;
    }
    if (differ) {
        set_external(s, "", 0, 0, 1);
        return;
    }
    char ip[NET_ADDR_TEXT];
    net_addr_text(&first, ip);
    set_external(s, ip, first.port, 1, 0);
}

void stun_step(stun *s, net_ms now, net_ms *wake)
{
    if (s->asking) {
        int all = 1;
        for (int i = 0; i < s->nsv; i++)
            if (s->sv[i].resolved && !s->sv[i].answered)
                all = 0;
        if (all || now >= s->deadline) {
            s->asking = 0;
            evaluate(s);
        } else if (s->deadline < *wake) {
            *wake = s->deadline;
            return;
        }
    }
    if (!s->asking && now >= s->next_at) {
        s->next_at = now + ASK_SECONDS * 1000;
        s->deadline = now + ANSWER_SECONDS * 1000;
        s->asking = 1;
        for (int i = 0; i < s->nsv; i++) {
            struct server *v = &s->sv[i];
            v->answered = 0;
            if (!v->resolved || now - v->resolved_at > RESOLVE_SECONDS * 1000L) {
                char ip[NET_ADDR_TEXT];
                int err = 0;
                v->resolved_at = now;
                v->resolved = net_resolve(v->host, ip, &err) == NET_OK && net_addr_set(&v->addr, ip, v->port) == 0;
                if (!v->resolved && !s->told)
                    s->log("stun: %s cannot be looked up (error %d)", v->host, err);
            }
            if (!v->resolved)
                continue;
            unsigned char msg[20];
            if (RAND_bytes(v->tx, sizeof v->tx) != 1)
                continue;
            stun_request(msg, v->tx);
            tls_quic_send_raw(s->l, &v->addr, msg, sizeof msg);
        }
        s->told = 1;
    }
    net_ms w = s->asking ? s->deadline : s->next_at;
    if (w < *wake)
        *wake = w;
}

int stun_external(const stun *s, char ip[NET_ADDR_TEXT], unsigned *port)
{
    if (!s || !s->known)
        return 0;
    snprintf(ip, NET_ADDR_TEXT, "%s", s->ext);
    *port = s->ext_port;
    return 1;
}

int stun_changed(stun *s)
{
    int c = s && s->changed;
    if (s)
        s->changed = 0;
    return c;
}

const char *stun_state(const stun *s, char *buf, size_t n)
{
    if (!s)
        return "-";
    if (s->known) {
        snprintf(buf, n, "%s:%u", s->ext, s->ext_port);
        return buf;
    }
    if (s->symmetric)
        return "symmetric";
    return s->told ? "none" : "asking";
}

void stun_free(stun *s)
{
    if (!s)
        return;
    tls_quic_set_stun(s->l, NULL, NULL);
    free(s);
}
