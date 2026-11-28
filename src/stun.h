/* Our QUIC address as seen from outside (STUN, RFC 5389), as Syncthing
 * finds it: Binding requests from the QUIC listener's own UDP socket to
 * two public STUN servers; the address both report is where devices
 * elsewhere can reach that socket through the router, and is announced as
 * quic://ADDRESS:PORT. The requests repeat every minute, which also keeps
 * the router's mapping open.
 *
 * Two servers that report different ports mean a router that gives every
 * destination its own port (symmetric NAT): nothing is announced then.
 * One that does not answer leaves the other's word. Server names are
 * looked up with the system's resolver, which waits (once an hour). */
#ifndef ST_STUN_H
#define ST_STUN_H

#include "net.h"
#include "tls.h"

#define STUN_DEFAULT_SERVERS "stun.syncthing.net:3478,stun.l.google.com:19302"

typedef struct stun stun;

/* servers: "host:port,host:port" (NULL: the default ones). The listener
 * must outlive the stun. */
stun *stun_new(tls_quic_listener *l, const char *servers, tls_log_fn log);
void stun_step(stun *s, net_ms now, net_ms *wake);
/* 1 and the address while one is known and usable. */
int stun_external(const stun *s, char ip[NET_ADDR_TEXT], unsigned *port);
/* 1 once after the address changed. */
int stun_changed(stun *s);
/* For STATUS: "IP:PORT", "asking", "symmetric" or "none". */
const char *stun_state(const stun *s, char *buf, size_t n);
void stun_free(stun *s);

/* Building and reading the messages (tests): a Binding request with the
 * transaction ID tx (20 bytes), and the mapped address of a success
 * answer to tx (0, or -1 when it is not one). */
void stun_request(unsigned char out[20], const unsigned char tx[12]);
int stun_parse(const unsigned char *p, size_t n, const unsigned char tx[12], net_addr *mapped);

#endif
