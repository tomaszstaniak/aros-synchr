#include "reach.h"

#include "bep.h"
#include "disco.h"
#include "frame.h"
#include "https.h"
#include "relay.h"
#include "stun.h"
#include "upnp.h"

#include <openssl/rand.h>

#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

#define MAX_INCOMING 8
#define HANDSHAKE_SECONDS 20
#define MAX_INVITED 4
#define MAX_LOOKUPS 32
#define LOOKUP_SECONDS 300
#define LOOKUP_MAX_PAUSE_SECONDS 900
#define ANNOUNCE_SECONDS 1800
#define ANNOUNCE_RETRY_SECONDS 300
/* After the addresses changed (a relay joined or lost), as Syncthing. */
#define ANNOUNCE_CHANGE_SECONDS 2
#define LOCAL_SECONDS 30
#define POOL_KEEP_SECONDS 3600
#define POOL_MAX 500
/* Relays tried at once; the first to accept the TCP connection is used
 * (nearest, roughly, as Syncthing chooses by latency). */
#define RACE_COUNT 8
#define RACE_SECONDS 5
#define RELAY_RETRY_MAX_SECONDS 300
/* A device that is not configured and connects: its Hello is waited for
 * this long, for the name to show; it is then remembered as asking. */
#define ASK_SECONDS 10
#define MAX_ASKING 4

struct incoming {
    tls_conn *c;
    char from[NET_IPV4_TEXT];
    net_ms deadline;
    const char *via; /* "incoming" (TCP) or "quic" */
};

struct invited {
    relay_dial *d;
    unsigned char peer[DEVID_BYTES];
    char from[NET_IPV4_TEXT];
};

struct asking {
    tls_conn *c;
    unsigned char peer[DEVID_BYTES];
    char from[NET_IPV4_TEXT];
    net_ms deadline;
    frame_rx rx;
};

struct lookup {
    int used;
    unsigned char peer[DEVID_BYTES];
    net_ms next;
    https_req *req;
};

struct reach {
    reach_options o;
    char lookup_url[300], announce_url[300], pool_url[300], fixed_relay[RELAY_URL_MAX];
    const tls_identity *id;
    unsigned char me[DEVID_BYTES];
    tls_log_fn log;
    reach_callbacks cb;
    int lsock, lsock6;
    char my6[NET_ADDR_TEXT]; /* our global IPv6 address, announced with the port; "" none */
    upnp *up;
    net_ms up_wake;
    tls_quic_listener *ql;
    stun *st;
    net_ms st_wake;
    net_ms my6_at;
    struct incoming in[MAX_INCOMING];
    struct invited inv[MAX_INVITED];

    relay_member *member;
    int joined, relay_failures;
    char joined_url[RELAY_URL_MAX];
    relay_addr *pool;
    int npool;
    net_ms pool_at, relay_next;
    https_req *pool_req;
    int race_sock[RACE_COUNT], race_idx[RACE_COUNT], racing;
    net_ms race_deadline;

    https_req *ann;
    net_ms ann_next;
    int announced; /* -1 not tried, 0 failed, 1 done */

    struct lookup lk[MAX_LOOKUPS];

    net_ms local_next;
    int64_t instance;
    char unknown[DEVID_TEXT_SIZE + NET_IPV4_TEXT + 2];
    struct asking ask[MAX_ASKING];
    reach_pending pend[REACH_MAX_PENDING];
    int again;
};

static long relay_backoff(int failures)
{
    long s = 10;
    while (failures-- > 0 && s < RELAY_RETRY_MAX_SECONDS)
        s *= 2;
    return s > RELAY_RETRY_MAX_SECONDS ? RELAY_RETRY_MAX_SECONDS : s;
}

static void copy_url(char *dst, size_t cap, const char *src, const char *dflt)
{
    snprintf(dst, cap, "%s", src && *src ? src : dflt);
}

reach *reach_new(const reach_options *o, const tls_identity *id, tls_log_fn log, const reach_callbacks *cb)
{
    reach *r = calloc(1, sizeof *r);
    if (!r)
        return NULL;
    r->o = *o;
    copy_url(r->lookup_url, sizeof r->lookup_url, o->lookup_url, REACH_LOOKUP_URL);
    copy_url(r->announce_url, sizeof r->announce_url, o->announce_url, REACH_ANNOUNCE_URL);
    copy_url(r->pool_url, sizeof r->pool_url, o->pool_url, REACH_POOL_URL);
    copy_url(r->fixed_relay, sizeof r->fixed_relay, o->fixed_relay, "");
    r->id = id;
    tls_identity_devid(id, r->me);
    r->log = log;
    r->cb = *cb;
    r->lsock = r->lsock6 = -1;
    r->announced = -1;
    for (int i = 0; i < RACE_COUNT; i++)
        r->race_sock[i] = -1;
    if (RAND_bytes((unsigned char *)&r->instance, sizeof r->instance) != 1)
        r->instance = (int64_t)net_now();
    if (o->listen_port) {
        int err = 0;
        if (net_tcp_listen(o->listen_port, &r->lsock, &err) == NET_OK) {
            log("listen: waiting for connections on TCP %u", o->listen_port);
        } else {
            log("listen: cannot listen on TCP %u (error %d); devices can reach us only through a relay", o->listen_port,
                err);
            r->lsock = -1;
        }
        if (o->quic && tls_quic_available())
            r->ql = tls_quic_listen(id, 4, o->listen_port, log);
        /* Our QUIC address from outside matters only to devices that look
         * us up through global discovery. */
        if (r->ql && o->global && !(r->st = stun_new(r->ql, NULL, log)))
            log("stun: out of memory");
        if (r->lsock >= 0 && o->upnp && !(r->up = upnp_new(o->listen_port, log)))
            log("upnp: out of memory; no port on the router");
        if (!net_has_ipv6()) {
            log("listen: no IPv6 on this system");
        } else if (net_tcp_listen6(o->listen_port, &r->lsock6, &err) == NET_OK) {
            log("listen: waiting for connections on TCP %u over IPv6 too", o->listen_port);
        } else {
            log("listen: cannot listen on TCP %u over IPv6 (error %d)", o->listen_port, err);
            r->lsock6 = -1;
        }
    }
    net_ms now = net_now();
    /* A few seconds first, for the relay to be joined: one announcement
     * then carries both. */
    r->ann_next = now + 5000;
    r->local_next = now;
    return r;
}

/* ---- connections that come in ---- */

static void accept_some(reach *r, net_ms now)
{
    for (int k = 0; k < 8; k++) {
        int ls = k < 4 ? r->lsock : r->lsock6;
        if (ls < 0)
            continue;
        int s = -1, err = 0;
        char from[NET_IPV4_TEXT];
        enum net_status st = net_accept(ls, &s, from, &err);
        if (st == NET_AGAIN) {
            k = k < 4 ? 3 : k; /* on to the other listener */
            continue;
        }
        if (st != NET_OK) {
            r->log("listen: accept failed (error %d)", err);
            k = k < 4 ? 3 : k;
            continue;
        }
        int slot = -1;
        for (int i = 0; i < MAX_INCOMING && slot < 0; i++)
            if (!r->in[i].c)
                slot = i;
        if (slot < 0) {
            r->log("listen: a connection from %s turned away: too many handshakes at once", from);
            net_close(s);
            continue;
        }
        tls_opts o;
        memset(&o, 0, sizeof o);
        o.sock = s;
        o.ip = from;
        o.server = 1;
        o.check = TLS_CHECK_DEVICE;
        r->log("listen: connection from %s", from);
        if (tls_start_opts(r->id, &o, r->log, &r->in[slot].c) != TLS_OK) {
            r->in[slot].c = NULL;
            continue;
        }
        snprintf(r->in[slot].from, sizeof r->in[slot].from, "%s", from);
        r->in[slot].deadline = now + HANDSHAKE_SECONDS * 1000;
        r->in[slot].via = "incoming";
    }
}

static void quic_accept_some(reach *r, net_ms now)
{
    if (!r->ql)
        return;
    tls_quic_listener_step(r->ql);
    for (int k = 0; k < 4; k++) {
        char from[NET_ADDR_TEXT];
        tls_conn *c = tls_quic_accept(r->ql, from);
        if (!c)
            return;
        int slot = -1;
        for (int i = 0; i < MAX_INCOMING && slot < 0; i++)
            if (!r->in[i].c)
                slot = i;
        if (slot < 0) {
            r->log("quic: a connection from %s turned away: too many handshakes at once", from);
            tls_abort(c);
            continue;
        }
        r->log("quic: connection from %s", from[0] ? from : "(unknown address)");
        r->in[slot].c = c;
        snprintf(r->in[slot].from, sizeof r->in[slot].from, "%s", from);
        r->in[slot].deadline = now + HANDSHAKE_SECONDS * 1000;
        r->in[slot].via = "quic";
    }
}

/* ---- devices that are not configured ---- */

static void note_pending(reach *r, const unsigned char peer[DEVID_BYTES], const char *name, const char *from)
{
    reach_pending *p = NULL, *oldest = &r->pend[0];
    for (int i = 0; i < REACH_MAX_PENDING && !p; i++)
        if (r->pend[i].used && memcmp(r->pend[i].id, peer, DEVID_BYTES) == 0)
            p = &r->pend[i];
    for (int i = 0; i < REACH_MAX_PENDING && !p; i++)
        if (!r->pend[i].used)
            p = &r->pend[i];
    if (!p) {
        for (int i = 1; i < REACH_MAX_PENDING; i++)
            if (r->pend[i].seen < oldest->seen)
                oldest = &r->pend[i];
        p = oldest;
        memset(p, 0, sizeof *p);
    }
    if (!p->used || memcmp(p->id, peer, DEVID_BYTES) != 0)
        memset(p, 0, sizeof *p);
    p->used = 1;
    memcpy(p->id, peer, DEVID_BYTES);
    if (name)
        snprintf(p->name, sizeof p->name, "%s", name);
    snprintf(p->from, sizeof p->from, "%s", from);
    p->seen = (long long)time(NULL);
}

/* Our Hello goes out at once (the device then sends its own without
 * waiting for anything else). */
static int ask_begin(reach *r, struct asking *a, const unsigned char peer[DEVID_BYTES], tls_conn *c, const char *from)
{
    pb_writer hello, out;
    pb_writer_init(&hello, BEP_HELLO_MAX);
    pb_writer_init(&out, BEP_HELLO_MAX + 6);
    bep_encode_hello(&hello, r->o.device_name ? r->o.device_name : "aros", REACH_CLIENT_NAME, REACH_CLIENT_VERSION,
                     (int64_t)time(NULL) * 1000000000);
    frame_put_hello(&out, &hello);
    int ok = !hello.error && !out.error && tls_queue(c, out.data, out.len) == TLS_OK;
    pb_writer_free(&hello);
    pb_writer_free(&out);
    if (!ok)
        return -1;
    memset(a, 0, sizeof *a);
    a->c = c;
    memcpy(a->peer, peer, DEVID_BYTES);
    snprintf(a->from, sizeof a->from, "%s", from);
    a->deadline = net_now() + ASK_SECONDS * 1000;
    frame_rx_init(&a->rx, BEP_HELLO_MAX + 6, BEP_HELLO_MAX + 6);
    return 0;
}

static void ask_end(reach *r, struct asking *a, const char *name)
{
    char text[DEVID_TEXT_SIZE];
    devid_format(a->peer, text);
    note_pending(r, a->peer, name, a->from);
    r->log("listen: device %s at %s, not in the configuration, %s%s%s; noted as asking to connect", text, a->from,
           name ? "calls itself \"" : "sent no name", name ? name : "", name ? "\"" : "");
    tls_abort(a->c);
    frame_rx_free(&a->rx);
    memset(a, 0, sizeof *a);
}

static void ask_step(reach *r, net_ms now)
{
    for (int i = 0; i < MAX_ASKING; i++) {
        struct asking *a = &r->ask[i];
        if (!a->c)
            continue;
        if (tls_flush_some(a->c) != TLS_OK) {
            ask_end(r, a, NULL);
            continue;
        }
        unsigned char buf[2048];
        size_t got = 0;
        int closed = 0;
        enum tls_result t = tls_read_some(a->c, buf, sizeof buf, &got, &closed);
        if (t == TLS_OK && got > 0 && frame_rx_feed(&a->rx, buf, got) == 0
            && frame_rx_next(&a->rx) == FRAME_HELLO) {
            bep_hello h;
            char name[REACH_NAME_MAX];
            name[0] = 0;
            if (bep_decode_hello(a->rx.body, a->rx.body_len, &h) == 0) {
                size_t k = 0;
                for (size_t j = 0; j < h.device_name.len && k + 1 < sizeof name; j++) {
                    unsigned char ch = h.device_name.data[j];
                    name[k++] = ch < 32 || ch == 127 ? '?' : (char)ch;
                }
                name[k] = 0;
            }
            ask_end(r, a, name[0] ? name : NULL);
            continue;
        }
        if (t != TLS_OK || now >= a->deadline)
            ask_end(r, a, NULL);
    }
}

size_t reach_pending_count(const reach *r)
{
    size_t n = 0;
    for (int i = 0; r && i < REACH_MAX_PENDING; i++)
        n += r->pend[i].used != 0;
    return n;
}

const reach_pending *reach_pending_get(const reach *r, size_t i)
{
    for (int k = 0; r && k < REACH_MAX_PENDING; k++)
        if (r->pend[k].used && i-- == 0)
            return &r->pend[k];
    return NULL;
}

static void hand_over(reach *r, const unsigned char peer[DEVID_BYTES], tls_conn *c, const char *via, const char *from)
{
    char text[DEVID_TEXT_SIZE];
    devid_format(peer, text);
    if (r->cb.offer(r->cb.ctx, peer, c, via, from))
        return;
    if (!r->cb.known(r->cb.ctx, peer)) {
        if (strcmp(via, "relay") == 0)
            from = "relay"; /* the relay's address says nothing about the device */
        snprintf(r->unknown, sizeof r->unknown, "%s@%s", text, from);
        int slot = -1;
        for (int i = 0; i < MAX_ASKING && slot < 0; i++)
            if (!r->ask[i].c)
                slot = i;
        if (slot >= 0 && ask_begin(r, &r->ask[slot], peer, c, from) == 0) {
            r->log("listen: device %s at %s is not in the configuration; waiting for its name", text, from);
            return;
        }
        r->log("listen: device %s at %s is not in the configuration; connection closed", text, from);
        note_pending(r, peer, NULL, from);
    } else {
        r->log("listen: device %s at %s already has a connection; this one closed", text, from);
    }
    tls_abort(c);
}

static void incoming_step(reach *r, net_ms now)
{
    for (int i = 0; i < MAX_INCOMING; i++) {
        struct incoming *in = &r->in[i];
        if (!in->c)
            continue;
        enum tls_result t = tls_connect_step(in->c);
        if (t == TLS_E_AGAIN && now < in->deadline)
            continue;
        if (t != TLS_OK) {
            r->log("listen: the connection from %s ended in the handshake: %s", in->from,
                   t == TLS_E_AGAIN ? "TIMEOUT" : tls_result_name(t));
            tls_abort(in->c);
            in->c = NULL;
            continue;
        }
        unsigned char peer[DEVID_BYTES];
        tls_peer_devid(in->c, peer);
        tls_conn *c = in->c;
        in->c = NULL;
        hand_over(r, peer, c, in->via ? in->via : "incoming", in->from);
    }
    for (int i = 0; i < MAX_INVITED; i++) {
        struct invited *v = &r->inv[i];
        if (!v->d)
            continue;
        tls_conn *c = NULL;
        const char *why = NULL;
        int s = relay_dial_step(v->d, now, &c, &why);
        if (s == 0)
            continue;
        if (s < 0) {
            r->log("relay: the session a device asked for failed: %s", why);
            relay_dial_abort(v->d);
        }
        v->d = NULL;
        if (s > 0)
            hand_over(r, v->peer, c, "relay", v->from);
    }
}

/* ---- the relay ---- */

static void on_pool_url(void *ctx, const char *url)
{
    reach *r = ctx;
    if (r->npool < POOL_MAX && relay_parse_url(url, &r->pool[r->npool]) == 0)
        r->npool++;
}

static void race_end(reach *r)
{
    for (int i = 0; i < RACE_COUNT; i++) {
        net_close(r->race_sock[i]);
        r->race_sock[i] = -1;
    }
    r->racing = 0;
}

static void relay_lost(reach *r, net_ms now, const char *why)
{
    long wait = relay_backoff(r->relay_failures++);
    r->log("relay: %s; another relay in %ld s", why, wait);
    r->relay_next = now + wait * 1000;
    if (r->joined) {
        r->joined = 0;
        r->joined_url[0] = 0;
        r->ann_next = now + ANNOUNCE_CHANGE_SECONDS * 1000;
        r->local_next = now;
    }
}

static void member_begin(reach *r, const relay_addr *a, net_ms now)
{
    if (!(r->member = relay_member_start(r->id, a, r->log)))
        relay_lost(r, now, "cannot start");
}

static void relay_step(reach *r, net_ms now)
{
    if (!r->o.relays)
        return;
    if (r->member) {
        relay_invitation inv;
        const char *why = NULL;
        for (;;) {
            int ev = relay_member_step(r->member, now, &inv, &why);
            if (ev == RELAY_EV_NONE)
                break;
            if (ev == RELAY_EV_JOINED) {
                const relay_addr *a = relay_member_addr(r->member);
                char id[DEVID_TEXT_SIZE];
                devid_format(a->id, id);
                /* What is announced: only the id of the address (Syncthing
                 * keeps no other part either). */
                if (a->has_id)
                    snprintf(r->joined_url, sizeof r->joined_url, "relay://%s:%u/?id=%s", a->ip, a->port, id);
                else
                    snprintf(r->joined_url, sizeof r->joined_url, "relay://%s:%u/", a->ip, a->port);
                r->joined = 1;
                r->relay_failures = 0;
                r->ann_next = now + ANNOUNCE_CHANGE_SECONDS * 1000;
                r->local_next = now;
                continue;
            }
            if (ev == RELAY_EV_INVITATION) {
                char text[DEVID_TEXT_SIZE];
                devid_format(inv.from, text);
                if (!r->cb.known(r->cb.ctx, inv.from))
                    r->log("relay: device %s, not in the configuration, asks for a session; taken to hear its name",
                           text);
                int slot = -1;
                for (int i = 0; i < MAX_INVITED && slot < 0; i++)
                    if (!r->inv[i].d)
                        slot = i;
                if (slot < 0) {
                    r->log("relay: device %s asks for a session; too many at once, not taken", text);
                    continue;
                }
                r->log("relay: device %s asks for a session", text);
                if ((r->inv[slot].d = relay_dial_invited(r->id, &inv, r->log)) != NULL) {
                    memcpy(r->inv[slot].peer, inv.from, DEVID_BYTES);
                    snprintf(r->inv[slot].from, sizeof r->inv[slot].from, "%s", inv.ip);
                }
                continue;
            }
            /* RELAY_EV_ENDED */
            relay_member_close(r->member);
            r->member = NULL;
            relay_lost(r, now, why ? why : "ended");
            return;
        }
        return;
    }

    if (r->racing) {
        int winner = -1;
        for (int i = 0; i < RACE_COUNT && winner < 0; i++) {
            if (r->race_sock[i] < 0)
                continue;
            int err = 0;
            enum net_status st = net_connect_finish(r->race_sock[i], &err);
            if (st == NET_OK)
                winner = r->race_idx[i];
            else if (st != NET_AGAIN) {
                net_close(r->race_sock[i]);
                r->race_sock[i] = -1;
            }
        }
        int open = 0;
        for (int i = 0; i < RACE_COUNT; i++)
            open += r->race_sock[i] >= 0;
        if (winner < 0 && open && now < r->race_deadline)
            return;
        race_end(r);
        if (winner < 0) {
            relay_lost(r, now, "none of the relays tried answered");
            return;
        }
        member_begin(r, &r->pool[winner], now);
        return;
    }

    if (r->pool_req) {
        int s = https_step(r->pool_req, now);
        if (s == 0)
            return;
        if (s > 0 && https_status(r->pool_req) == 200) {
            size_t len;
            const char *body = https_body(r->pool_req, &len);
            if (!r->pool)
                r->pool = calloc(POOL_MAX, sizeof *r->pool);
            r->npool = 0;
            if (r->pool)
                json_strings(body, len, "url", on_pool_url, r);
            r->pool_at = now;
            r->log("relay: %d relays in the public list", r->npool);
        } else if (s > 0) {
            r->log("relay: the list of relays: HTTP %d", https_status(r->pool_req));
        }
        https_free(r->pool_req);
        r->pool_req = NULL;
        if (r->npool == 0) {
            relay_lost(r, now, "no list of relays");
            return;
        }
    }

    if (now < r->relay_next)
        return;
    if (r->fixed_relay[0]) {
        relay_addr a;
        if (relay_parse_url(r->fixed_relay, &a) != 0) {
            r->log("relay: not a usable relay address: %s", r->fixed_relay);
            r->o.relays = 0;
            return;
        }
        member_begin(r, &a, now);
        return;
    }
    if (r->npool == 0 || now - r->pool_at > POOL_KEEP_SECONDS * 1000L) {
        if (!(r->pool_req = https_start(r->id, r->pool_url, "GET", NULL, r->log)))
            relay_lost(r, now, "cannot ask for the list of relays");
        return;
    }
    /* RACE_COUNT different relays at random. */
    int n = r->npool < RACE_COUNT ? r->npool : RACE_COUNT;
    for (int i = 0; i < n; i++) {
        unsigned v = 0;
        int idx;
        for (int tries = 0;; tries++) {
            RAND_bytes((unsigned char *)&v, sizeof v);
            idx = (int)(v % (unsigned)r->npool);
            int dup = 0;
            for (int k = 0; k < i; k++)
                dup |= r->race_idx[k] == idx;
            if (!dup || tries > 20)
                break;
        }
        int err = 0;
        r->race_idx[i] = idx;
        enum net_status st = net_connect_start(r->pool[idx].ip, r->pool[idx].port, &r->race_sock[i], &err);
        if (st != NET_OK && st != NET_AGAIN)
            r->race_sock[i] = -1;
    }
    r->racing = 1;
    r->race_deadline = now + RACE_SECONDS * 1000;
}

/* ---- announcements ---- */

/* Our global IPv6 address, looked at again every few minutes (it
 * changes with the network's prefix). Announced as it is: a server or
 * device cannot fill it in from a packet that came over IPv4. */
static void refresh_ipv6(reach *r, net_ms now)
{
    if (r->lsock6 < 0 || (r->my6_at && now - r->my6_at < 300 * 1000))
        return;
    char a[NET_ADDR_TEXT];
    int err = 0;
    r->my6_at = now;
    if (net_local_ipv6(a, &err) != NET_OK)
        a[0] = 0;
    if (strcmp(a, r->my6) != 0) {
        if (a[0])
            r->log("listen: our IPv6 address is %s", a);
        else if (r->my6[0])
            r->log("listen: no global IPv6 address any more");
        snprintf(r->my6, sizeof r->my6, "%s", a);
        r->ann_next = now + ANNOUNCE_CHANGE_SECONDS * 1000;
        r->local_next = now;
    }
}

static int our_addresses(const reach *r, char tcp[40], char tcp6[80], char ext[80], char quic[40], char qext[80],
                         const char *list[6])
{
    int n = 0;
    char sip[NET_ADDR_TEXT];
    unsigned sport;
    if (r->ql) {
        snprintf(quic, 40, "quic://0.0.0.0:%u", r->o.listen_port);
        list[n++] = quic;
    }
    if (r->st && stun_external(r->st, sip, &sport)) {
        snprintf(qext, 80, "quic://%s:%u", sip, sport);
        list[n++] = qext;
    }
    char eip[NET_ADDR_TEXT];
    unsigned eport;
    if (r->up && upnp_external(r->up, eip, &eport)) {
        snprintf(ext, 80, "tcp://%s:%u", eip, eport);
        list[n++] = ext;
    }
    if (r->lsock >= 0) {
        snprintf(tcp, 40, "tcp://0.0.0.0:%u", r->o.listen_port);
        list[n++] = tcp;
    }
    if (r->lsock6 >= 0 && r->my6[0]) {
        snprintf(tcp6, 80, "tcp://[%s]:%u", r->my6, r->o.listen_port);
        list[n++] = tcp6;
    }
    if (r->joined)
        list[n++] = r->joined_url;
    return n;
}

static void announce_step(reach *r, net_ms now)
{
    char tcp[40], tcp6[80], ext[80], quic[40], qext[80];
    const char *list[6];
    refresh_ipv6(r, now);
    if (upnp_changed(r->up)) {
        r->ann_next = now + ANNOUNCE_CHANGE_SECONDS * 1000;
        r->local_next = now;
    }
    int n = our_addresses(r, tcp, tcp6, ext, quic, qext, list);

    if (r->o.local_announce && now >= r->local_next) {
        r->local_next = now + LOCAL_SECONDS * 1000;
        unsigned char pkt[DISCO_MAX_PACKET];
        int err = 0;
        size_t len = n ? disco_build(r->me, list, n, r->instance, pkt, sizeof pkt) : 0;
        if (len && disco_send(pkt, len, r->o.local_port, &err) != 0 && err)
            r->log("local: announcement not sent (error %d)", err);
    }

    if (!r->o.global)
        return;
    if (r->ann) {
        int s = https_step(r->ann, now);
        if (s == 0)
            return;
        int status = s > 0 ? https_status(r->ann) : 0;
        if (status >= 200 && status < 300) {
            long again = https_header_seconds(r->ann, "Reannounce-After");
            r->ann_next = now + (again > 0 ? again : ANNOUNCE_SECONDS) * 1000L;
            if (r->announced != 1) {
                char all[600];
                size_t o = 0;
                all[0] = 0;
                for (int i = 0; i < n && o < sizeof all; i++)
                    o += (size_t)snprintf(all + o, sizeof all - o, "%s%s", i ? ", " : "", list[i]);
                r->log("global: announced (%s)", all);
            }
            r->announced = 1;
        } else {
            long again = s > 0 ? https_header_seconds(r->ann, "Retry-After") : -1;
            if (s > 0)
                r->log("global: announcement refused: HTTP %d", status);
            r->ann_next = now + (again > 0 ? again : ANNOUNCE_RETRY_SECONDS) * 1000L;
            r->announced = 0;
        }
        https_free(r->ann);
        r->ann = NULL;
        return;
    }
    if (now < r->ann_next || n == 0)
        return;
    char body[RELAY_URL_MAX + 300];
    size_t o = (size_t)snprintf(body, sizeof body, "{\"addresses\":[");
    for (int i = 0; i < n && o < sizeof body; i++)
        o += (size_t)snprintf(body + o, sizeof body - o, "%s\"%s\"", i ? "," : "", list[i]);
    if (o < sizeof body)
        snprintf(body + o, sizeof body - o, "]}");
    if (!(r->ann = https_start(r->id, r->announce_url, "POST", body, r->log))) {
        r->ann_next = now + ANNOUNCE_RETRY_SECONDS * 1000L;
        r->announced = 0;
    }
}

/* ---- lookups ---- */

typedef struct {
    const char *urls[16];
    char store[16][300];
    int n;
} found_list;

static void on_address(void *ctx, const char *url)
{
    found_list *f = ctx;
    if (f->n < 16 && strlen(url) < sizeof f->store[0]) {
        snprintf(f->store[f->n], sizeof f->store[0], "%s", url);
        f->urls[f->n] = f->store[f->n];
        f->n++;
    }
}

void reach_lookup(reach *r, const unsigned char peer[DEVID_BYTES])
{
    if (!r->o.global)
        return;
    struct lookup *l = NULL, *free_slot = NULL;
    for (int i = 0; i < MAX_LOOKUPS && !l; i++) {
        if (r->lk[i].used && memcmp(r->lk[i].peer, peer, DEVID_BYTES) == 0)
            l = &r->lk[i];
        else if (!r->lk[i].used && !free_slot)
            free_slot = &r->lk[i];
    }
    net_ms now = net_now();
    if (!l) {
        if (!free_slot)
            return;
        l = free_slot;
        l->used = 1;
        memcpy(l->peer, peer, DEVID_BYTES);
        l->next = 0;
    }
    if (l->req || now < l->next)
        return;
    char id[DEVID_TEXT_SIZE], url[400];
    devid_format(peer, id);
    snprintf(url, sizeof url, "%s%sdevice=%s", r->lookup_url, strchr(r->lookup_url, '?') ? "&" : "?", id);
    l->next = now + LOOKUP_SECONDS * 1000L;
    l->req = https_start(r->id, url, "GET", NULL, r->log);
    r->again = 1;
}

static void lookup_step(reach *r, net_ms now)
{
    for (int i = 0; i < MAX_LOOKUPS; i++) {
        struct lookup *l = &r->lk[i];
        if (!l->req)
            continue;
        int s = https_step(l->req, now);
        if (s == 0)
            continue;
        char id[DEVID_TEXT_SIZE];
        devid_format(l->peer, id);
        int status = s > 0 ? https_status(l->req) : 0;
        if (status == 200) {
            found_list f;
            size_t len;
            const char *body = https_body(l->req, &len);
            f.n = 0;
            json_strings(body, len, "addresses", on_address, &f);
            r->log("global: device %.7s has %d address(es)", id, f.n);
            r->cb.found(r->cb.ctx, l->peer, f.urls, f.n);
        } else if (s > 0) {
            long again = https_header_seconds(l->req, "Retry-After");
            r->log("global: device %.7s: %s", id, status == 404 ? "not known there" : "lookup refused");
            if (status != 404)
                r->log("global: HTTP %d", status);
            /* The server's pause, but no longer than a quarter of an hour:
             * a device set up just now announces itself within minutes. */
            if (again > 0)
                l->next = now + (again < LOOKUP_MAX_PAUSE_SECONDS ? again : LOOKUP_MAX_PAUSE_SECONDS) * 1000L;
        }
        https_free(l->req);
        l->req = NULL;
    }
}

/* ---- the whole ---- */

void reach_step(reach *r, net_ms now, net_ms *wake)
{
    r->again = 0;
    accept_some(r, now);
    quic_accept_some(r, now);
    if (r->st) {
        net_ms sw = now + 3600 * 1000;
        stun_step(r->st, now, &sw);
        r->st_wake = sw;
        if (stun_changed(r->st)) {
            r->ann_next = now + ANNOUNCE_CHANGE_SECONDS * 1000;
            r->local_next = now;
        }
    }
    if (r->up) {
        net_ms uw = now + 3600 * 1000;
        upnp_step(r->up, now, &uw);
        r->up_wake = uw;
    }
    incoming_step(r, now);
    ask_step(r, now);
    relay_step(r, now);
    announce_step(r, now);
    lookup_step(r, now);

    net_ms w = *wake;
#define EARLIER(t) do { net_ms t_ = (t); if (t_ < w) w = t_; } while (0)
    for (int i = 0; i < MAX_INCOMING; i++)
        if (r->in[i].c)
            EARLIER(r->in[i].deadline);
    for (int i = 0; i < MAX_INVITED; i++)
        if (r->inv[i].d)
            EARLIER(relay_dial_deadline(r->inv[i].d));
    for (int i = 0; i < MAX_ASKING; i++)
        if (r->ask[i].c)
            EARLIER(r->ask[i].deadline);
    if (r->o.relays) {
        if (r->member)
            EARLIER(relay_member_deadline(r->member));
        else if (r->racing)
            EARLIER(r->race_deadline);
        else if (r->pool_req)
            EARLIER(https_deadline(r->pool_req));
        else
            EARLIER(r->relay_next);
    }
    if (r->o.local_announce)
        EARLIER(r->local_next);
    if (r->up)
        EARLIER(r->up_wake);
    if (r->ql)
        EARLIER(tls_quic_listener_next_event(r->ql));
    if (r->st)
        EARLIER(r->st_wake);
    for (int i = 0; i < MAX_INCOMING; i++)
        if (r->in[i].c && tls_is_quic(r->in[i].c))
            EARLIER(tls_next_event(r->in[i].c));
    if (r->o.global)
        EARLIER(r->ann ? https_deadline(r->ann) : r->ann_next);
    for (int i = 0; i < MAX_LOOKUPS; i++)
        if (r->lk[i].req)
            EARLIER(https_deadline(r->lk[i].req));
#undef EARLIER
    if (w < now)
        w = now;
    *wake = w;
}

int reach_want(const reach *r, net_wait_item *it)
{
    int n = 0, sock, rd, wr;
#define ADD(s, a, b) do { if (n < REACH_MAX_ITEMS) { it[n].sock = (s); it[n].rd = (a); it[n].wr = (b); it[n].ready = 0; n++; } } while (0)
    if (r->again)
        return -1;
    if (r->lsock >= 0)
        ADD(r->lsock, 1, 0);
    if (r->lsock6 >= 0)
        ADD(r->lsock6, 1, 0);
    if (r->up && n < REACH_MAX_ITEMS && upnp_want(r->up, &it[n]))
        n++;
    if (r->ql)
        ADD(tls_quic_listener_socket(r->ql), 1, 0);
    for (int i = 0; i < MAX_INCOMING; i++)
        if (r->in[i].c) {
            if (tls_want(r->in[i].c, 0, &sock, &rd, &wr))
                return -1;
            ADD(sock, rd, wr);
        }
    for (int i = 0; i < MAX_ASKING; i++)
        if (r->ask[i].c) {
            if (tls_want(r->ask[i].c, 1, &sock, &rd, &wr))
                return -1;
            ADD(sock, rd, wr);
        }
    for (int i = 0; i < MAX_INVITED; i++)
        if (r->inv[i].d) {
            relay_dial_want(r->inv[i].d, &sock, &rd, &wr);
            ADD(sock, rd, wr);
        }
    if (r->member) {
        if (relay_member_want(r->member, &sock, &rd, &wr))
            return -1;
        ADD(sock, rd, wr);
    }
    for (int i = 0; i < RACE_COUNT; i++)
        if (r->race_sock[i] >= 0)
            ADD(r->race_sock[i], 0, 1);
    const https_req *reqs[2] = { r->pool_req, r->ann };
    for (int i = 0; i < 2; i++)
        if (reqs[i]) {
            if (https_want(reqs[i], &sock, &rd, &wr))
                return -1;
            ADD(sock, rd, wr);
        }
    for (int i = 0; i < MAX_LOOKUPS; i++)
        if (r->lk[i].req) {
            if (https_want(r->lk[i].req, &sock, &rd, &wr))
                return -1;
            ADD(sock, rd, wr);
        }
#undef ADD
    return n;
}

void reach_status(const reach *r, char *out, size_t n)
{
    char port[12] = "-";
    if (r->lsock >= 0)
        snprintf(port, sizeof port, "%u", r->o.listen_port);
    char ub[80], sb[80];
    snprintf(out, n, "listen=%s relay=%s announced=%s unknown=%s ipv6=%s upnp=%s quic=%s", port,
             r->joined ? r->joined_url : "-", r->announced < 0 ? "-" : r->announced ? "yes" : "no",
             r->unknown[0] ? r->unknown : "-", r->lsock6 < 0 ? "-" : r->my6[0] ? r->my6 : "listening",
             r->up ? upnp_state(r->up, ub, sizeof ub) : "-",
             !r->ql ? "-" : r->st ? stun_state(r->st, sb, sizeof sb) : "listening");
}

void reach_free(reach *r)
{
    if (!r)
        return;
    for (int i = 0; i < MAX_INCOMING; i++)
        if (r->in[i].c)
            tls_abort(r->in[i].c);
    for (int i = 0; i < MAX_INVITED; i++)
        relay_dial_abort(r->inv[i].d);
    for (int i = 0; i < MAX_ASKING; i++)
        if (r->ask[i].c) {
            tls_abort(r->ask[i].c);
            frame_rx_free(&r->ask[i].rx);
        }
    relay_member_close(r->member);
    race_end(r);
    https_free(r->pool_req);
    https_free(r->ann);
    for (int i = 0; i < MAX_LOOKUPS; i++)
        https_free(r->lk[i].req);
    upnp_free(r->up);
    stun_free(r->st);
    tls_quic_listener_free(r->ql); /* the socket goes with its last connection */
    net_close(r->lsock);
    net_close(r->lsock6);
    free(r->pool);
    free(r);
}
