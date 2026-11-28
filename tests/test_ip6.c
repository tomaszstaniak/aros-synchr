/* IPv6 addresses as text (ip6.c): what is accepted, and the form written. */
#include "../src/ip6.h"

#include <stdio.h>
#include <string.h>

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void round_trip(const char *in, const char *out)
{
    unsigned char a[16];
    unsigned sc = 99;
    char text[IP6_TEXT];
    int rc = ip6_parse(in, a, &sc);
    CHECK(rc == 0, "refused: %s", in);
    if (rc == 0) {
        ip6_text(a, sc, text);
        CHECK(strcmp(text, out) == 0, "%s written as %s, expected %s", in, text, out);
    }
}

int main(void)
{
    round_trip("::1", "::1");
    round_trip("::", "::");
    round_trip("2001:db8::1", "2001:db8::1");
    round_trip("2001:0DB8:0000:0000:0000:0000:0000:0001", "2001:db8::1");
    round_trip("fe80::1%3", "fe80::1%3");
    round_trip("1:0:0:2:0:0:0:3", "1:0:0:2::3");
    round_trip("1:2:3:4:5:6:7:8", "1:2:3:4:5:6:7:8");
    round_trip("1::", "1::");
    round_trip("1:0:2:3:4:5:6:7", "1:0:2:3:4:5:6:7"); /* one zero group stays */
    const char *bad[] = { "", ":", ":::", "1:::2", "1::2::3", "12345::", "1:2:3:4:5:6:7:8:9", "1:2:3:4:5:6:7",
                          "g::1", "::1%", "::1%x", "1.2.3.4", "::ffff:1.2.3.4", "[::1]", "1:", "1::2:" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        CHECK(!ip6_is_text(bad[i]), "accepted: \"%s\"", bad[i]);
    unsigned char a[16];
    unsigned sc;
    CHECK(ip6_parse("2001:db8::ff00:42:8329", a, &sc) == 0 && a[0] == 0x20 && a[1] == 0x01 && a[15] == 0x29 && a[12] == 0x00
          && a[13] == 0x42 && sc == 0, "bytes of 2001:db8::ff00:42:8329");
    printf("test_ip6: %d checks, %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
