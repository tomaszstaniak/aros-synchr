/* STUN messages (stun.c): the request, and the mapped address read from
 * answers (XOR-MAPPED-ADDRESS over MAPPED-ADDRESS, IPv4 and IPv6). */
#include "../src/stun.h"

#include <stdio.h>
#include <string.h>

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const unsigned char tx[12] = { 0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86, 0xfa, 0x87, 0xdf, 0xae };
static const unsigned char cookie[4] = { 0x21, 0x12, 0xa4, 0x42 };

/* An answer with the given attributes. */
static size_t answer(unsigned char *out, const unsigned char *attrs, size_t alen)
{
    out[0] = 0x01;
    out[1] = 0x01;
    out[2] = (unsigned char)(alen >> 8);
    out[3] = (unsigned char)alen;
    memcpy(out + 4, cookie, 4);
    memcpy(out + 8, tx, 12);
    memcpy(out + 20, attrs, alen);
    return 20 + alen;
}

int main(void)
{
    unsigned char req[20], msg[200];
    stun_request(req, tx);
    CHECK(req[0] == 0 && req[1] == 1 && req[2] == 0 && req[3] == 0 && memcmp(req + 4, cookie, 4) == 0
          && memcmp(req + 8, tx, 12) == 0, "request bytes");

    /* XOR-MAPPED-ADDRESS 192.0.2.1:32853 (RFC 5769, 2.2) */
    unsigned char x4[12] = { 0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
    unsigned port = 32853 ^ 0x2112;
    x4[6] = (unsigned char)(port >> 8);
    x4[7] = (unsigned char)port;
    const unsigned char ip[4] = { 192, 0, 2, 1 };
    for (int i = 0; i < 4; i++)
        x4[8 + i] = ip[i] ^ cookie[i];
    net_addr m;
    size_t n = answer(msg, x4, sizeof x4);
    CHECK(stun_parse(msg, n, tx, &m) == 0 && m.family == 4 && memcmp(m.a, ip, 4) == 0 && m.port == 32853,
          "XOR-MAPPED-ADDRESS IPv4");

    /* MAPPED-ADDRESS first, then XOR-MAPPED-ADDRESS: the XOR one wins. */
    unsigned char both[24] = { 0x00, 0x01, 0x00, 0x08, 0x00, 0x01, 0x01, 0xbb, 10, 0, 0, 1 };
    memcpy(both + 12, x4, 12);
    n = answer(msg, both, sizeof both);
    CHECK(stun_parse(msg, n, tx, &m) == 0 && m.port == 32853, "the XOR address is preferred");
    n = answer(msg, both, 12);
    CHECK(stun_parse(msg, n, tx, &m) == 0 && m.port == 443 && m.a[0] == 10, "MAPPED-ADDRESS alone");

    /* IPv6 2001:db8::1 port 40000 */
    unsigned char x6[24] = { 0x00, 0x20, 0x00, 0x14, 0x00, 0x02, 0, 0 };
    unsigned p6 = 40000 ^ 0x2112;
    x6[6] = (unsigned char)(p6 >> 8);
    x6[7] = (unsigned char)p6;
    const unsigned char ip6[16] = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    unsigned char key[16];
    memcpy(key, cookie, 4);
    memcpy(key + 4, tx, 12);
    for (int i = 0; i < 16; i++)
        x6[8 + i] = ip6[i] ^ key[i];
    n = answer(msg, x6, sizeof x6);
    CHECK(stun_parse(msg, n, tx, &m) == 0 && m.family == 6 && memcmp(m.a, ip6, 16) == 0 && m.port == 40000,
          "XOR-MAPPED-ADDRESS IPv6");

    /* Not ours, not an answer, cut short */
    unsigned char other[12];
    memcpy(other, tx, 12);
    other[0] ^= 1;
    n = answer(msg, x4, sizeof x4);
    CHECK(stun_parse(msg, n, other, &m) != 0, "an answer to another request taken");
    msg[1] = 0x11;
    CHECK(stun_parse(msg, n, tx, &m) != 0, "an error answer taken");
    msg[1] = 0x01;
    CHECK(stun_parse(msg, n - 4, tx, &m) != 0, "a cut answer taken");
    CHECK(stun_parse(msg, 20, tx, &m) != 0, "an answer without an address taken");
    printf("test_stun: %d checks, %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
