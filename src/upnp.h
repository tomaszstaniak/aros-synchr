/* A port on the router for connections from outside (UPnP IGD), as
 * Syncthing does when NAT traversal is on:
 *
 * - the router is looked for with SSDP (an M-SEARCH to 239.255.255.250
 *   port 1900 for an InternetGatewayDevice), its description read over
 *   HTTP for the WANIPConnection or WANPPPConnection control URL;
 * - AddPortMapping asks for the same port outside as inside (TCP), for
 *   an hour, renewed every half hour; a port the router refuses is
 *   replaced by a random one (three tries);
 * - GetExternalIPAddress gives the address to announce. A private
 *   address there (a second router in front) makes the mapping useless:
 *   it is not announced.
 *
 * Nothing here waits: upnp_step does what can be done and returns. Only
 * upnp_free gives the router a second to remove the mapping. Routers
 * named by host name instead of a numeric address are not used. */
#ifndef ST_UPNP_H
#define ST_UPNP_H

#include "net.h"
#include "tls.h"

typedef struct upnp upnp;

upnp *upnp_new(unsigned internal_port, tls_log_fn log);
/* *wake: when it wants to be called again even without socket events. */
void upnp_step(upnp *u, net_ms now, net_ms *wake);
/* At most one wait item; returns how many (0 or 1). */
int upnp_want(const upnp *u, net_wait_item *it);
/* The external address and port while a usable mapping is held: 1 and
 * ip/port filled, otherwise 0. */
int upnp_external(const upnp *u, char ip[NET_ADDR_TEXT], unsigned *port);
/* 1 once after the external address changed (taken, lost, another). */
int upnp_changed(upnp *u);
/* For STATUS: "IP:PORT", "searching", "none" (no router answered) or
 * "unusable" (a private external address). */
const char *upnp_state(const upnp *u, char *buf, size_t n);
/* Removes the mapping (best effort, a second at most) and frees. */
void upnp_free(upnp *u);

#endif
