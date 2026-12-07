/* The engine's configuration file: the devices this one synchronises
 * with and the folders, each folder shared with one device. Plain text,
 * made to be read and changed by hand:
 *
 *     # a comment
 *     name aros                  this device's name, shown on the others
 *
 *     device office              a device and a name for it, used below
 *       id AAAAAAA-BBBBBBB-...   its Device ID
 *       address 192.168.1.10:22000    or [2001:db8::1]:22000, quic://192.168.1.10:22000, or: dynamic
 *
 *       ignore-folder photos     a folder it offers that is not wanted (any number)
 *
 *     ignore-device BBBBBBB-...  a device that asked to connect and is not wanted
 *                                (any number, anywhere in the file)
 *
 *     folder documents           a folder ID, the same as on the device
 *       path Work:Documents      the folder here (to the end of the line)
 *       with office              the device it is shared with
 *       rescan 60                seconds between readings (optional)
 *       type send-receive        or send-only (the device's changes are not
 *                                taken), receive-only (changes made here are
 *                                not sent); optional
 *       versions 5               old versions kept per file in .stversions when
 *                                the device's change replaces or deletes a
 *                                file; 0 keeps none (optional, default 5)
 *
 * `address dynamic` (or no address line at all) leaves the address to
 * discovery: the device is found on the local network by its own
 * announcements (disco.h), or through Syncthing's global discovery, and
 * reached directly or through a relay (reach.h).
 *
 * Before the first device, how this device can be reached (reach.h);
 * each line is optional, the defaults are Syncthing's:
 *
 *     listen 22000               the TCP port for connections that come in, or off
 *     global-discovery on        announce and look up through global discovery (on/off)
 *     relays on                  be reachable through a relay, and use relays (on/off)
 *     local-announce on          announce on the local network (on/off)
 *     upnp on                    ask the router for a port for the listener (on/off)
 *     quic on                    listen for QUIC on the same port (UDP) and announce it (on/off)
 *     discovery-server URL       another global discovery server (https://...)
 *     relay URL                  a relay of one's own instead of the public ones (relay://...)
 *     charset ISO-8859-2         the character set of file names on disk (optional;
 *                                ENV:CHARSET on AROS, UTF-8 elsewhere)
 *
 * Indentation and blank lines mean nothing; a line belongs to the
 * `device` or `folder` line before it. Names and folder IDs have no
 * spaces. A file that is not understood is refused as a whole, with the
 * line number: nothing is guessed. */
#ifndef ST_CONF_H
#define ST_CONF_H

#include "devid.h"

#include <stddef.h>

#define CONF_RESCAN_DEFAULT 60
#define CONF_MAX_DEVICES 32
#define CONF_MAX_FOLDERS 100 /* in all; LINK_MAX_FOLDERS of link.h per device */

typedef struct {
    char *name;
    unsigned char id[DEVID_BYTES];
    char *ip; /* numeric IPv4 or IPv6 (no brackets); NULL (and port 0): dynamic, found by discovery */
    unsigned port;
    int quic; /* the typed address is quic://IP:PORT */
    char **ignored_folders; /* folder IDs it offers that are not wanted */
    size_t nignored_folders;
} conf_device;

typedef struct {
    char *id;
    char *path;
    size_t device; /* index into devices */
    long rescan_seconds;
    int type;     /* CONF_SEND_RECEIVE, CONF_SEND_ONLY, CONF_RECEIVE_ONLY */
    int versions; /* old versions kept per file; 0: none */
} conf_folder;

enum { CONF_SEND_RECEIVE = 0, CONF_SEND_ONLY, CONF_RECEIVE_ONLY };
#define CONF_VERSIONS_DEFAULT 5

#define CONF_LISTEN_DEFAULT 22000

typedef struct {
    char *name; /* this device; "aros" when not given */
    unsigned listen_port; /* 0: off */
    int global_discovery, relays, local_announce, upnp, quic;
    char *discovery_server; /* NULL: Syncthing's */
    char *relay;            /* NULL: the public pool */
    char *charset;          /* NULL: the system's (names.h) */
    conf_device *devices;
    size_t ndevices;
    conf_folder *folders;
    size_t nfolders;
    unsigned char (*ignored)[DEVID_BYTES]; /* devices that asked to connect and are not wanted */
    size_t nignored;
} conf;

/* Kept for older callers: a file without folders or devices is always
 * accepted now (the engine then waits for devices to ask). */
extern int conf_allow_no_folder;

/* Reads the file. 0 on success; otherwise *c is empty and why says what
 * is wrong and where. */
int conf_load(const char *path, conf *c, char *why, size_t why_len);
/* The same from text in memory (tests). */
int conf_parse(const char *text, conf *c, char *why, size_t why_len);
/* Writes the configuration as a file that conf_load reads back the
 * same: to PATH.new first, which then replaces PATH, so a failure leaves
 * the previous file. 0 or -1 (why says what failed). Names, folder IDs
 * and paths that the format cannot hold (empty, a line break; a space in
 * a name or folder ID) are refused. */
int conf_save(const char *path, const conf *c, char *why, size_t why_len);
void conf_free(conf *c);
/* Devices and folders that are not wanted (the window's Ignore). The
 * adders return 0, or -1 when out of memory; adding one twice is no
 * change. */
int conf_ignore_device(conf *c, const unsigned char id[DEVID_BYTES]);
int conf_device_ignored(const conf *c, const unsigned char id[DEVID_BYTES]);
int conf_ignore_folder(conf_device *d, const char *folder_id);
int conf_folder_ignored(const conf_device *d, const char *folder_id);
/* An empty configuration with the defaults (for a program that makes a
 * new one). */
void conf_init(conf *c);

#endif
