/* The two-way state of one folder (state format 2): our record of every
 * entry, as the FileInfo we announce for it (our version vector and
 * sequence), with what the disk showed when the record was made, plus
 * our index ID and the highest sequence ever recorded. Same file as
 * format 1 (state_path), same container (stfile.h).
 *
 *   aros-syncthing-state 2
 *   folder <hex of the folder ID>
 *   dest <hex of the folder path>
 *   peer <peer Device ID>
 *   device <our Device ID>
 *   index <our index ID, 16 hex digits>
 *   sequence <highest sequence recorded>
 *   peerindex <the peer's index ID, 16 hex digits> <its highest sequence processed>
 *   count <number of entries>
 *   entry <hex of the encoded FileInfo> <disk size> <disk mtime s> <disk mtime ns> <flags>
 *   ...
 *   end <SHA-256>
 *
 * Rule (docs/backlog/two-way-sync.md, section 2): a record is written
 * here before its sequence is announced, so every announced sequence is
 * in this file and none is used twice. A file that does not match in any
 * detail is rejected as a whole. */
#ifndef ST_DB_H
#define ST_DB_H

#include "devid.h"
#include "finfo.h"

#include <stddef.h>
#include <stdint.h>

#define DB_MAX_ENTRIES 100000
/* The disk date was within the file system's date resolution of the
 * scan, or a served block did not match: hash on the next scan whatever
 * size and date say. */
#define DB_HASH_NEXT 1u

typedef struct {
    finfo f;
    int64_t disk_size, disk_mtime_s;
    int32_t disk_mtime_ns;
    unsigned flags;
    int status; /* for the caller, kept in memory only */
} db_entry;

typedef struct {
    uint64_t index_id;
    int64_t sequence;
    uint64_t peer_index_id;
    int64_t peer_sequence;
    db_entry *e;
    size_t n, cap;
    size_t *slot; /* open-addressing name index: entry position + 1, 0 empty */
    size_t slots;
    unsigned long gen; /* changes with every entry put or removed and every sequence taken */
} db;

typedef struct {
    const char *folder_id, *dest;
    const unsigned char *peer_id, *device_id;
    /* The file keeps the peer's entries (tw.c): index and sequence are
     * the peer's, and entries of any type are taken (a symbolic link the
     * peer announces is kept as it was announced). */
    int peer_entries;
} db_binding;

/* 1: no state file; 0: loaded; 2: a format 1 (receive-only) state is
 * there, to be migrated by the caller (state_load reads it); -1: present
 * but rejected (why). */
int db_load(const char *path, const db_binding *b, db *out, char *why, size_t why_len);
int db_save(const char *path, const db_binding *b, const db *d, char *why, size_t why_len);

/* The same in pieces (tw.c writes large states between other work):
 * begin writes the header to <path>.tmp; each step adds up to `entries`
 * entries and returns 0 (more to come), 1 (done: the file is in place),
 * -1 (failed: why) or -2 (the records changed since begin: nothing
 * written, start again). 1, -1 and -2 free the saver. The fields of
 * entries that change without a put (disk fields, flags) are the
 * caller's to watch. */
typedef struct db_saver db_saver;
db_saver *db_save_begin(const char *path, const db_binding *b, const db *d, char *why, size_t why_len);
int db_save_step(db_saver *s, const db *d, size_t entries, char *why, size_t why_len);
void db_save_abort(db_saver *s);

db_entry *db_find(db *d, const char *name);
/* Copies f in; replaces an entry of the same name (its disk fields and
 * flags are reset). NULL when out of memory or full. */
db_entry *db_put(db *d, const finfo *f);
void db_remove(db *d, const char *name);
/* The next sequence number for a new record (and counts it as used). */
int64_t db_next_sequence(db *d);
void db_free(db *d);

#endif
