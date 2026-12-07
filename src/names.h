/* File names between the index and the disk.
 *
 * Names in Syncthing's index are UTF-8. AROS file systems keep names in
 * the system's 8-bit character set, which Locale prefs write to
 * ENV:CHARSET (ISO-8859-2 for Polish); without it the set is ISO-8859-1.
 * Every name inside the engine is the index's UTF-8 form; it becomes the
 * disk's form only when a path is made (names_to_disk), and a name read
 * from a directory is turned back at once (names_from_disk).
 *
 * A name with a character the system's set cannot hold is never changed
 * to something that fits: it is not synchronised, and the log says why.
 * Elsewhere (the host) the disk is UTF-8 and nothing is converted. */
#ifndef ST_NAMES_H
#define ST_NAMES_H

#include <stddef.h>

/* The system's set: ENV:CHARSET on AROS, UTF-8 elsewhere. Called once at
 * start; names_set_charset afterwards replaces it. */
void names_init_system(void);
/* By name ("ISO-8859-2", "UTF-8", ...; case, '-', '_' and spaces do not
 * matter). 0, or -1 for a set not known here (nothing changes). */
int names_set_charset(const char *name);
const char *names_charset(void);

/* index -> disk; malloc'd, NULL when a character has no place in the set
 * (or the UTF-8 is broken, or out of memory). */
char *names_to_disk(const char *utf8);
/* disk -> index; malloc'd, NULL when a byte has no character in the set. */
char *names_from_disk(const char *bytes);

/* 1 when s holds n bytes of valid UTF-8. */
int names_utf8_valid(const char *s, size_t n);
/* Reads one code point at *p and moves *p past it; -1 when broken. */
long names_utf8_next(const char **p);
/* Case-folded copy (malloc'd): ASCII, Latin-1, Latin Extended-A, Greek
 * and Cyrillic letters to lower case, as a case-insensitive file system
 * compares them. NULL on broken UTF-8 or out of memory. */
char *names_fold(const char *utf8);
long names_fold_cp(long cp);

#endif
