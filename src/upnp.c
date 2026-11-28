#include "upnp.h"

#include <openssl/rand.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SSDP_IP "239.255.255.250"
#define SSDP_PORT 1900
#define SEARCH_SECONDS 3
#define HTTP_SECONDS 5
#define RETRY_SECONDS 600      /* no router, or it refused: look again after this */
#define LEASE_SECONDS 3600
#define RENEW_SECONDS 1800
#define RESPONSE_MAX 65536

enum { U_IDLE, U_SEARCH, U_DESC, U_MAP, U_EXTIP };

struct http {
    int sock, connected;
    char *req;
    size_t req_len, sent;
    char *resp;
    size_t len, cap;
    net_ms deadline;
};

struct upnp {
    unsigned iport;
    tls_log_fn log;
    int state;
    net_ms next_at, deadline;
    int udp;
    struct http h;
    char ctl_ip[NET_ADDR_TEXT];  /* the router's HTTP address */
    unsigned ctl_port;
    char ctl_path[300];          /* control URL path */
    char service[120];           /* service type */
    char desc_path[300];
    char lan_ip[NET_ADDR_TEXT];  /* our address towards the router */
    unsigned want_port;          /* asked for now */
    int tries;
    char ext_ip[NET_ADDR_TEXT];
    unsigned ext_port, mapped_port;
    int usable, changed, found, told_none;
};

static void http_close(struct http *h)
{
    net_close(h->sock);
    free(h->req);
    free(h->resp);
    memset(h, 0, sizeof *h);
    h->sock = -1;
}

static int http_start(struct http *h, const char *ip, unsigned port, char *req, net_ms now)
{
    int err = 0;
    http_close(h);
    h->req = req;
    h->req_len = strlen(req);
    enum net_status st = net_connect_start(ip, port, &h->sock, &err);
    if (st != NET_OK && st != NET_AGAIN) {
        http_close(h);
        return -1;
    }
    h->connected = st == NET_OK;
    h->deadline = now + HTTP_SECONDS * 1000;
    return 0;
}

/* 0 more to do, 1 the whole answer is in (the router closed), -1 failed. */
static int http_step(upnp *u, struct http *h, net_ms now)
{
    int err = 0;
    if (now >= h->deadline)
        return -1;
    if (!h->connected) {
        enum net_status st = net_connect_finish(h->sock, &err);
        if (st == NET_AGAIN)
            return 0;
        if (st != NET_OK)
            return -1;
        h->connected = 1;
        char me[NET_ADDR_TEXT];
        if (net_local_ip(h->sock, me, &err) == NET_OK)
            snprintf(u->lan_ip, sizeof u->lan_ip, "%s", me);
    }
    while (h->sent < h->req_len) {
        size_t done = 0;
        enum net_status st = net_send(h->sock, h->req + h->sent, h->req_len - h->sent, &done, &err);
        if (st == NET_AGAIN)
            return 0;
        if (st != NET_OK)
            return -1;
        h->sent += done;
    }
    for (;;) {
        if (h->cap - h->len < 4096) {
            size_t nc = h->cap ? h->cap * 2 : 8192;
            char *n = nc > RESPONSE_MAX ? NULL : realloc(h->resp, nc + 1);
            if (!n)
                return -1;
            h->resp = n;
            h->cap = nc;
        }
        size_t got = 0;
        enum net_status st = net_recv(h->sock, h->resp + h->len, h->cap - h->len, &got, &err);
        if (st == NET_AGAIN)
            return 0;
        if (st == NET_CLOSED || (st == NET_OK && got == 0)) {
            h->resp[h->len] = 0;
            return 1;
        }
        if (st != NET_OK)
            return -1;
        h->len += got;
    }
}

static int http_status(const struct http *h)
{
    int code = 0;
    return h->resp && sscanf(h->resp, "HTTP/%*d.%*d %d", &code) == 1 ? code : 0;
}

static const char *http_body(const struct http *h)
{
    const char *b = h->resp ? strstr(h->resp, "\r\n\r\n") : NULL;
    return b ? b + 4 : "";
}

/* The text between <tag> and </tag> (a namespace prefix allowed) after
 * from; 0 or -1. */
static int xml_value(const char *from, const char *tag, char *out, size_t n, const char **end)
{
    char open[80];
    snprintf(open, sizeof open, "%s>", tag);
    const char *p = from;
    while ((p = strstr(p, open)) != NULL) {
        if (p > from && (p[-1] == '<' || p[-1] == ':')) {
            const char *v = p + strlen(open);
            const char *e = strstr(v, "</");
            if (!e)
                return -1;
            size_t len = (size_t)(e - v);
            while (len && (*v == ' ' || *v == '\n' || *v == '\r' || *v == '\t'))
                v++, len--;
            while (len && (v[len - 1] == ' ' || v[len - 1] == '\n' || v[len - 1] == '\r' || v[len - 1] == '\t'))
                len--;
            if (len >= n)
                return -1;
            memcpy(out, v, len);
            out[len] = 0;
            if (end)
                *end = e;
            return 0;
        }
        p += strlen(open);
    }
    return -1;
}

/* http://IP[:PORT]/path -> parts; 0 or -1 (host names are not taken). */
static int parse_url(const char *url, char ip[NET_ADDR_TEXT], unsigned *port, char *path, size_t pn)
{
    if (strncmp(url, "http://", 7) != 0)
        return -1;
    const char *h = url + 7, *slash = strchr(h, '/');
    size_t hl = slash ? (size_t)(slash - h) : strlen(h);
    char host[80];
    if (hl >= sizeof host)
        return -1;
    memcpy(host, h, hl);
    host[hl] = 0;
    char *colon = strchr(host, ':');
    *port = 80;
    if (colon) {
        *colon = 0;
        long p = strtol(colon + 1, NULL, 10);
        if (p < 1 || p > 65535)
            return -1;
        *port = (unsigned)p;
    }
    if (!net_is_ipv4(host))
        return -1;
    snprintf(ip, NET_ADDR_TEXT, "%.40s", host);
    snprintf(path, pn, "%s", slash ? slash : "/");
    return 0;
}

static int starts_nocase(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++)
        if ((*s | 32) != (*prefix | 32))
            return 0;
    return 1;
}

static int private_ipv4(const char *ip)
{
    unsigned a, b, c, d;
    if (sscanf(ip, "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
        return 1;
    return a == 10 || a == 127 || a == 0 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168)
           || (a == 100 && b >= 64 && b < 128) || (a == 169 && b == 254);
}

upnp *upnp_new(unsigned internal_port, tls_log_fn log)
{
    upnp *u = calloc(1, sizeof *u);
    if (!u)
        return NULL;
    u->iport = internal_port;
    u->log = log;
    u->udp = -1;
    u->h.sock = -1;
    u->state = U_IDLE;
    u->next_at = 0;
    return u;
}

static void set_external(upnp *u, const char *ip, unsigned port, int usable)
{
    int same = strcmp(u->ext_ip, ip) == 0 && u->ext_port == port && u->usable == usable;
    snprintf(u->ext_ip, sizeof u->ext_ip, "%s", ip);
    u->ext_port = port;
    u->usable = usable;
    if (!same)
        u->changed = 1;
}

static void give_up(upnp *u, net_ms now, const char *why)
{
    http_close(&u->h);
    net_close(u->udp);
    u->udp = -1;
    if (u->ext_ip[0])
        set_external(u, "", 0, 0);
    u->mapped_port = 0;
    u->found = 0;
    u->state = U_IDLE;
    u->next_at = now + RETRY_SECONDS * 1000L;
    if (why)
        u->log("upnp: %s; looked for again in %d min", why, RETRY_SECONDS / 60);
}

static void ssdp_target(char ip[NET_ADDR_TEXT], unsigned *port)
{
    snprintf(ip, NET_ADDR_TEXT, "%s", SSDP_IP);
    *port = SSDP_PORT;
#ifdef NET_TEST_HOOKS
    const char *t = getenv("STPOC_UPNP_SSDP"); /* host tests: a router of their own on loopback */
    if (t && strchr(t, ':')) {
        snprintf(ip, NET_ADDR_TEXT, "%.*s", (int)(strchr(t, ':') - t), t);
        *port = (unsigned)atoi(strchr(t, ':') + 1);
    }
#endif
}

static void search_begin(upnp *u, net_ms now)
{
    int err = 0;
    char ip[NET_ADDR_TEXT];
    unsigned port;
    ssdp_target(ip, &port);
    if (net_udp_open(&u->udp, &err) != NET_OK) {
        give_up(u, now, "no UDP socket for the search");
        return;
    }
    static const char *types[] = { "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
                                   "urn:schemas-upnp-org:device:InternetGatewayDevice:2" };
    for (int i = 0; i < 2; i++) {
        char msg[400];
        int n = snprintf(msg, sizeof msg,
                         "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nST: %s\r\nMAN: \"ssdp:discover\"\r\n"
                         "MX: 2\r\n\r\n",
                         types[i]);
        net_udp_sendto(u->udp, ip, port, msg, (size_t)n, &err);
    }
    u->state = U_SEARCH;
    u->deadline = now + SEARCH_SECONDS * 1000;
}

static char *soap(const upnp *u, const char *action, const char *args)
{
    char body[1500], *req = malloc(2600);
    if (!req)
        return NULL;
    snprintf(body, sizeof body,
             "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:%s xmlns:u=\"%s\">%s</u:%s>"
             "</s:Body></s:Envelope>",
             action, u->service, args, action);
    snprintf(req, 2600,
             "POST %s HTTP/1.1\r\nHost: %s:%u\r\nContent-Type: text/xml; charset=\"utf-8\"\r\n"
             "SOAPAction: \"%s#%s\"\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n%s",
             u->ctl_path, u->ctl_ip, u->ctl_port, u->service, action, (unsigned long)strlen(body), body);
    return req;
}

static void map_begin(upnp *u, net_ms now)
{
    char args[600];
    snprintf(args, sizeof args,
             "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort><NewProtocol>TCP</NewProtocol>"
             "<NewInternalPort>%u</NewInternalPort><NewInternalClient>%s</NewInternalClient><NewEnabled>1</NewEnabled>"
             "<NewPortMappingDescription>synchr</NewPortMappingDescription><NewLeaseDuration>%d</NewLeaseDuration>",
             u->want_port, u->iport, u->lan_ip, LEASE_SECONDS);
    char *req = soap(u, "AddPortMapping", args);
    if (!req || http_start(&u->h, u->ctl_ip, u->ctl_port, req, now) != 0) {
        give_up(u, now, "the router cannot be reached");
        return;
    }
    u->state = U_MAP;
}

static void random_port(upnp *u)
{
    unsigned short r = 0;
    if (RAND_bytes((unsigned char *)&r, sizeof r) != 1)
        r = (unsigned short)(net_now() & 0xffff);
    u->want_port = 1024 + (unsigned)r % (65535 - 1024);
}

void upnp_step(upnp *u, net_ms now, net_ms *wake)
{
    int err = 0;
    if (u->state == U_IDLE) {
        if (now < u->next_at) {
            if (u->next_at < *wake)
                *wake = u->next_at;
            return;
        }
        if (u->found) { /* renewal: straight to the router we know */
            u->want_port = u->mapped_port ? u->mapped_port : u->iport;
            u->tries = 0;
            map_begin(u, now);
        } else {
            search_begin(u, now);
        }
    }
    if (u->state == U_SEARCH) {
        for (;;) {
            char buf[2048], from[NET_ADDR_TEXT];
            size_t got = 0;
            enum net_status st = net_udp_recv(u->udp, buf, sizeof buf - 1, &got, from, &err);
            if (st != NET_OK)
                break;
            buf[got] = 0;
            /* LOCATION: header, any case */
            for (char *line = buf; line && *line;) {
                char *nl = strstr(line, "\r\n");
                if (nl)
                    *nl = 0;
                if (starts_nocase(line, "location:")) {
                    const char *v = line + 9;
                    while (*v == ' ')
                        v++;
                    if (parse_url(v, u->ctl_ip, &u->ctl_port, u->desc_path, sizeof u->desc_path) == 0) {
                        char *req = malloc(600);
                        if (req)
                            snprintf(req, 600, "GET %s HTTP/1.1\r\nHost: %s:%u\r\nConnection: close\r\n\r\n",
                                     u->desc_path, u->ctl_ip, u->ctl_port);
                        net_close(u->udp);
                        u->udp = -1;
                        if (!req || http_start(&u->h, u->ctl_ip, u->ctl_port, req, now) != 0) {
                            give_up(u, now, "the router's description cannot be read");
                            return;
                        }
                        u->log("upnp: a router answered at %s:%u", u->ctl_ip, u->ctl_port);
                        u->state = U_DESC;
                        break;
                    }
                }
                line = nl ? nl + 2 : NULL;
            }
            if (u->state != U_SEARCH)
                break;
        }
        if (u->state == U_SEARCH) {
            if (now >= u->deadline) {
                net_close(u->udp);
                u->udp = -1;
                u->state = U_IDLE;
                u->next_at = now + RETRY_SECONDS * 1000L;
                if (!u->told_none)
                    u->log("upnp: no router answered (no UPnP on this network); looked for again every %d min",
                           RETRY_SECONDS / 60);
                u->told_none = 1;
            } else if (u->deadline < *wake) {
                *wake = u->deadline;
            }
            return;
        }
    }
    if (u->state == U_DESC || u->state == U_MAP || u->state == U_EXTIP) {
        int r = http_step(u, &u->h, now);
        if (r == 0) {
            if (u->h.deadline < *wake)
                *wake = u->h.deadline;
            return;
        }
        int code = r > 0 ? http_status(&u->h) : 0;
        const char *body = r > 0 ? http_body(&u->h) : "";
        if (u->state == U_DESC) {
            /* The first WANIPConnection or WANPPPConnection service. */
            const char *p = body, *end = NULL;
            char type[120], ctl[300];
            int ok = 0;
            while (!ok && xml_value(p, "serviceType", type, sizeof type, &end) == 0) {
                p = end;
                if ((strstr(type, ":WANIPConnection:") || strstr(type, ":WANPPPConnection:"))
                    && xml_value(p, "controlURL", ctl, sizeof ctl, NULL) == 0) {
                    snprintf(u->service, sizeof u->service, "%s", type);
                    if (strncmp(ctl, "http://", 7) == 0) {
                        char ip[NET_ADDR_TEXT];
                        unsigned port;
                        ok = parse_url(ctl, ip, &port, u->ctl_path, sizeof u->ctl_path) == 0;
                        if (ok) {
                            snprintf(u->ctl_ip, sizeof u->ctl_ip, "%s", ip);
                            u->ctl_port = port;
                        }
                    } else {
                        snprintf(u->ctl_path, sizeof u->ctl_path, "%s%.290s", ctl[0] == '/' ? "" : "/", ctl);
                        ok = 1;
                    }
                }
            }
            if (code != 200 || !ok || !u->lan_ip[0]) {
                give_up(u, now, code != 200 ? "the router's description could not be read"
                                            : "the router offers no port mappings");
                return;
            }
            u->found = 1;
            u->want_port = u->iport;
            u->tries = 0;
            map_begin(u, now);
            return;
        }
        if (u->state == U_MAP) {
            if (code == 200) {
                u->mapped_port = u->want_port;
                char *req = soap(u, "GetExternalIPAddress", "");
                if (!req || http_start(&u->h, u->ctl_ip, u->ctl_port, req, now) != 0) {
                    give_up(u, now, "the router cannot be reached");
                    return;
                }
                u->state = U_EXTIP;
                return;
            }
            char ecode[16] = "";
            xml_value(body, "errorCode", ecode, sizeof ecode, NULL);
            if (++u->tries < 4 && r > 0) {
                u->log("upnp: the router refused port %u (%s); trying another", u->want_port,
                       ecode[0] ? ecode : "no reason");
                random_port(u);
                map_begin(u, now);
                return;
            }
            give_up(u, now, "the router refused a port mapping");
            return;
        }
        /* U_EXTIP */
        char ip[NET_ADDR_TEXT] = "";
        int got_ip = code == 200 && xml_value(body, "NewExternalIPAddress", ip, sizeof ip, NULL) == 0 && net_is_ipv4(ip);
        http_close(&u->h);
        u->state = U_IDLE;
        u->next_at = now + RENEW_SECONDS * 1000L;
        if (!got_ip) {
            give_up(u, now, "the router does not say its external address");
            return;
        }
        int usable = !private_ipv4(ip);
        if (strcmp(ip, u->ext_ip) != 0 || u->ext_port != u->mapped_port || usable != u->usable)
            u->log(usable ? "upnp: port %u on the router leads here; external address %s:%u"
                          : "upnp: port %u mapped, but the router's external address %s is private (another router in "
                            "front); not announced",
                   u->mapped_port, ip, u->mapped_port);
        set_external(u, ip, u->mapped_port, usable);
        if (u->next_at < *wake)
            *wake = u->next_at;
    }
}

int upnp_want(const upnp *u, net_wait_item *it)
{
    if (u->state == U_SEARCH && u->udp >= 0) {
        it->sock = u->udp;
        it->rd = 1;
        it->wr = 0;
        it->ready = 0;
        return 1;
    }
    if ((u->state == U_DESC || u->state == U_MAP || u->state == U_EXTIP) && u->h.sock >= 0) {
        it->sock = u->h.sock;
        it->rd = u->h.connected && u->h.sent >= u->h.req_len;
        it->wr = !it->rd;
        it->ready = 0;
        return 1;
    }
    return 0;
}

int upnp_external(const upnp *u, char ip[NET_ADDR_TEXT], unsigned *port)
{
    if (!u || !u->usable || !u->ext_ip[0])
        return 0;
    snprintf(ip, NET_ADDR_TEXT, "%s", u->ext_ip);
    *port = u->ext_port;
    return 1;
}

int upnp_changed(upnp *u)
{
    int c = u && u->changed;
    if (u)
        u->changed = 0;
    return c;
}

const char *upnp_state(const upnp *u, char *buf, size_t n)
{
    if (!u)
        return "off";
    if (u->ext_ip[0] && u->usable) {
        snprintf(buf, n, "%s:%u", u->ext_ip, u->ext_port);
        return buf;
    }
    if (u->ext_ip[0])
        return "unusable";
    return u->told_none && !u->found ? "none" : "searching";
}

void upnp_free(upnp *u)
{
    if (!u)
        return;
    if (u->found && u->mapped_port && u->lan_ip[0]) {
        /* The mapping goes with us (it would lapse within the hour anyway). */
        char args[300];
        snprintf(args, sizeof args,
                 "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort><NewProtocol>TCP</NewProtocol>",
                 u->mapped_port);
        char *req = soap(u, "DeletePortMapping", args);
        net_ms now = net_now();
        if (req && http_start(&u->h, u->ctl_ip, u->ctl_port, req, now) == 0) {
            u->h.deadline = now + 1000;
            int r;
            while ((r = http_step(u, &u->h, net_now())) == 0) {
                int err = 0;
                net_wait_rw(u->h.sock, u->h.connected && u->h.sent >= u->h.req_len,
                            !(u->h.connected && u->h.sent >= u->h.req_len), u->h.deadline, &err);
            }
            u->log("upnp: port %u on the router %s", u->mapped_port,
                   r > 0 && http_status(&u->h) == 200 ? "given back" : "left to lapse");
        }
    }
    http_close(&u->h);
    net_close(u->udp);
    free(u);
}
