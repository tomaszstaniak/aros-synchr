/* Ignore patterns: the file .stignore at the root of a folder, written
 * as for Syncthing (docs.syncthing.net, "Ignoring Files"):
 *
 *     // a comment
 *     *.bak          any file or directory of that name, at any depth
 *     /build         only at the root
 *     **.o           ** also crosses '/'; ? one character; [a-z] a class
 *     !keep.bak      not ignored (the first pattern that matches decides)
 *     (?i)Thumbs.db  case does not matter ((?d) is read and has no effect)
 *
 * A pattern that matches a directory covers everything in it. On AROS,
 * whose file systems ignore case, case never matters. #include lines are
 * not supported: they are skipped and reported. The file is UTF-8; text
 * that is not (written by an AROS editor) is read in the system's
 * character set (names.h). .stignore is not synchronised, as in
 * Syncthing. */
#ifndef ST_IGNORE_H
#define ST_IGNORE_H

#include <stddef.h>
#include <stdint.h>

typedef struct ign ign;

/* The patterns of root/.stignore; an empty set when there is no file.
 * NULL only when out of memory. Lines that cannot be used are counted
 * (ign_skipped) and the first is described in ign_problem. */
ign *ign_load(const char *root);
/* From text (tests, and ign_load). */
ign *ign_parse(const char *text, size_t len);
void ign_free(ign *g);

/* 1 when name (UTF-8, '/'-separated, relative to the root) is ignored. */
int ign_match(const ign *g, const char *name);
/* Any pattern starting with '!': an ignored directory may then hold
 * names that are not ignored, so it is still read. */
int ign_has_negations(const ign *g);
size_t ign_count(const ign *g);
size_t ign_skipped(const ign *g);
const char *ign_problem(const ign *g);
/* Did root/.stignore change (size or date, appearing, disappearing)
 * since g was loaded? */
int ign_changed(const ign *g, const char *root);

#endif
