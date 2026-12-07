/* File names between the index (UTF-8) and an 8-bit disk (names.c), and
 * the ignore patterns (ignore.c). */
#include "../src/ignore.h"
#include "../src/names.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void roundtrip(const char *utf8, const char *disk)
{
    char *d = names_to_disk(utf8);
    CHECK(d && strcmp(d, disk) == 0, "to disk \"%s\" in %s", utf8, names_charset());
    char *u = d ? names_from_disk(d) : NULL;
    CHECK(u && strcmp(u, utf8) == 0, "back from disk \"%s\"", utf8);
    free(d);
    free(u);
}

static int ig(const char *patterns, const char *name)
{
    ign *g = ign_parse(patterns, strlen(patterns));
    int r = g ? ign_match(g, name) : -1;
    ign_free(g);
    return r;
}

int main(void)
{
    /* UTF-8 disk (the host): nothing converted, broken UTF-8 refused. */
    CHECK(names_set_charset("utf8") == 0, "utf8 by another spelling");
    roundtrip("Zażółć gęślą jaźń.txt", "Zażółć gęślą jaźń.txt");
    CHECK(names_to_disk("a\xC5") == NULL, "broken UTF-8 accepted");
    CHECK(names_from_disk("a\xFF") == NULL, "broken UTF-8 from disk accepted");

    /* Polish system: ISO-8859-2. */
    CHECK(names_set_charset("iso-8859-2") == 0, "ISO-8859-2 known");
    CHECK(strcmp(names_charset(), "ISO-8859-2") == 0, "name kept: %s", names_charset());
    roundtrip("Zażółć gęślą jaźń.txt", "Za\xBF\xF3\xB3\xE6 g\xEA\xB6l\xB1 ja\xBC\xF1.txt");
    roundtrip("ĄĆĘŁŃÓŚŹŻ", "\xA1\xC6\xCA\xA3\xD1\xD3\xA6\xAC\xAF");
    char *d = names_to_disk("日本.txt");
    CHECK(d == NULL, "Japanese written in ISO-8859-2");
    free(d);
    d = names_to_disk("café €");
    CHECK(d == NULL, "the euro sign has no place in ISO-8859-2");
    free(d);
    char *u = names_from_disk("a\x85" "b");
    CHECK(u == NULL, "a C1 control byte became a character");
    free(u);

    /* Latin-1 and the AROS One default "ISO-8859-1 + Euro". */
    CHECK(names_set_charset("ISO-8859-1 + Euro") == 0, "ISO-8859-1 + Euro known");
    roundtrip("Café €5", "Caf\xE9 \xA4" "5");
    CHECK(names_set_charset("ISO-8859-1") == 0, "ISO-8859-1 known");
    roundtrip("Größe", "Gr\xF6\xDF" "e");
    d = names_to_disk("ż");
    CHECK(d == NULL, "ż written in Latin-1");
    free(d);
    CHECK(names_set_charset("no-such-set") == -1, "an unknown set accepted");
    CHECK(strcmp(names_charset(), "ISO-8859-1") == 0, "an unknown set changed the current one");
    CHECK(names_set_charset("Windows-1251") == 0 && names_set_charset("KOI8-R") == 0, "Cyrillic sets known");
    roundtrip("Привет", "\xF0\xD2\xC9\xD7\xC5\xD4");

    /* Folding, as a case-insensitive file system compares. */
    char *f = names_fold("ŻÓŁW Ab ÉCOLE Δ Ж");
    CHECK(f && strcmp(f, "żółw ab école δ ж") == 0, "fold: %s", f ? f : "(null)");
    free(f);

    /* Ignore patterns (host: case matters unless (?i)). */
    names_set_charset("UTF-8");
    CHECK(ig("*.bak\n", "a.bak") == 1, "*.bak at the root");
    CHECK(ig("*.bak\n", "dir/sub/a.bak") == 1, "*.bak at any depth");
    CHECK(ig("*.bak\n", "a.bak.txt") == 0, "*.bak matched a.bak.txt");
    CHECK(ig("/build\n", "build/x.o") == 1, "/build covers what is in it");
    CHECK(ig("/build\n", "src/build") == 0, "/build is only at the root");
    CHECK(ig("build\n", "src/build/x") == 1, "build at any depth");
    CHECK(ig("**.o\n", "a/b/c.o") == 1, "** crosses '/'");
    CHECK(ig("a/*.o\n", "a/b/c.o") == 0, "* does not cross '/'");
    CHECK(ig("?.txt\n", "ż.txt") == 1, "? is one character, not one byte");
    CHECK(ig("[a-c]x\n", "bx") == 1 && ig("[a-c]x\n", "dx") == 0, "class");
    CHECK(ig("[!a-c]x\n", "dx") == 1, "negated class");
    CHECK(ig("!keep.bak\n*.bak\n", "keep.bak") == 0, "! first wins");
    CHECK(ig("*.bak\n!keep.bak\n", "keep.bak") == 1, "the first match decides");
    CHECK(ig("!foo/bar\nfoo\n", "foo/bar/x") == 0 && ig("!foo/bar\nfoo\n", "foo/baz") == 1, "negation inside");
    CHECK(ig("Thumbs.db\n", "thumbs.db") == 0, "case matters on the host");
    CHECK(ig("(?i)Thumbs.db\n", "THUMBS.DB") == 1, "(?i)");
    CHECK(ig("(?d)(?i)*.TMP\n", "x.tmp") == 1, "prefixes in any order");
    CHECK(ig("// comment\n\n#include other\n", "comment") == 0, "comment and include are not patterns");
    CHECK(ig("\\*star\n", "*star") == 1 && ig("\\*star\n", "xstar") == 0, "escaped *");
    CHECK(ig("ZAŻÓŁĆ\n", "zażółć") == 0 && ig("(?i)ZAŻÓŁĆ\n", "zażółć") == 1, "folding outside ASCII");
    {
        const char *t = "a\n#include x\n\n";
        ign *g = ign_parse(t, strlen(t));
        CHECK(g && ign_count(g) == 1 && ign_skipped(g) == 1 && strstr(ign_problem(g), "line 2"),
              "include reported");
        ign_free(g);
    }
    {
        /* Written by an AROS editor in ISO-8859-2: read in the system's set. */
        names_set_charset("ISO-8859-2");
        const char *t = "\xBF\xF3\xB3w*\n";
        ign *g = ign_parse(t, strlen(t));
        CHECK(g && ign_match(g, "żółwik"), "8-bit .stignore");
        ign_free(g);
        names_set_charset("UTF-8");
    }
    {
        const char *t = "!x\ny\n";
        ign *g = ign_parse(t, strlen(t));
        CHECK(g && ign_has_negations(g), "negations seen");
        ign_free(g);
    }

    printf("names: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
