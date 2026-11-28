/* IPv6 addresses as text, without the system's inet_pton/inet_ntop (not
 * plain C calls on every AROS): eight groups of hex digits with at most
 * one "::", an optional "%N" interface index (link-local); no brackets,
 * no IPv4 tail. Pure C, no sockets (the window uses it through conf.c). */
#ifndef ST_IP6_H
#define ST_IP6_H

#define IP6_TEXT 48

/* 0 with out (network order) and *scope (0 when none), or -1. */
int ip6_parse(const char *text, unsigned char out[16], unsigned *scope);
/* The shortest usual form: lower case, the longest run of two or more
 * zero groups as "::". */
void ip6_text(const unsigned char a[16], unsigned scope, char out[IP6_TEXT]);
int ip6_is_text(const char *text);

#endif
