<img src="assets/icon/Synchr-512.png" width="128" align="right" alt="Synchr icon">

# Synchr

Synchr keeps files on your AROS computer the same as on your other
computers and your phone. Put a file in a drawer on AROS and it appears
in a folder on your PC; change it on the PC and the change comes back to
AROS. It works with Syncthing, so the other side can be Windows, macOS,
Linux or Android.

Home page: https://tomaszstaniak.github.io/aros-synchr/

![The Synchr window: this computer's Device ID, one connected device and two folders that are up to date](docs/images/synchr-window.png)

## What is Syncthing?

[Syncthing](https://syncthing.net) is a free, open-source program that
keeps folders the same on several devices. The devices talk to each other
directly; your files are not stored on anyone's server and there is no
account to create. Each device has a Device ID, a long code that the
devices use to recognise each other, and you choose which folders each
device gets.

Syncthing itself does not run on AROS. Synchr is a separate program for
AROS that speaks Syncthing's protocol, so to your other devices your AROS
computer looks like one more Syncthing device. On the other computers you
use the ordinary Syncthing. Synchr is not made by the Syncthing project.

## What you can do with it

- Work on a document on AROS and find it on your PC, or the other way
  round.
- Keep a copy of your AROS work on another computer, updated as you go.
- Bring photos or music from a phone that runs Syncthing to AROS.

Synchr copies new, changed and deleted files in both directions. If the
same file was changed on both sides before they met, nothing is lost: the
other version is kept next to it as a conflict copy.

The other computer does not have to be on the same network. Synchr finds
it through Syncthing's public servers, as Syncthing does, and when a
router stands in the way the connection goes through one of Syncthing's
relays. The devices check each other's Device ID and everything between
them is encrypted, so a relay cannot read your files.

Synchr keeps working when you close its window, and it can start with the
system.

Each folder can send and receive, only send (a copy of your AROS work kept
elsewhere, untouched by changes made there) or only receive. When the
other computer changes or deletes a file, Synchr keeps the version that
was on AROS in the folder's `.stversions` drawer, the last 5 of each
file. A `.stignore` file in the folder lists names to leave out, written
as for Syncthing. File names with Polish, German, French and other
letters are written in the character set chosen in Locale prefs.

## Getting started

1. Install Syncthing on your other computer or phone if it is not there
   yet ([downloads](https://syncthing.net/downloads/)).
2. Install Synchr on AROS (below) and double-click it. The window shows
   your AROS computer's Device ID.
3. In Syncthing, Add Remote Device: pick the AROS computer from the
   nearby devices, or type its Device ID.
4. Synchr asks under "Waiting for your answer" whether to accept the
   other computer, and later which drawer should hold a folder it shares
   with you. Click Add each time.

The [step-by-step guide](https://tomaszstaniak.github.io/aros-synchr/setup.html)
goes through every click on both computers and says what to do when
something does not connect.

## Installation

With apkg:

```
apkg install synchr
```

Or download the archive for your system from the
[releases](https://github.com/tomaszstaniak/aros-synchr/releases), unpack
it anywhere and double-click Synchr.

| System | Archive |
|---|---|
| ABIv11 distributions, x86_64 PC | `Synchr-<version>-aros-x86_64-abiv11-pc.zip` |
| Mainline AROS x86_64 (ABIv1), a nightly from 2026-11-24 or later | `Synchr-<version>-aros-x86_64-abiv1-pc.zip` |
| Raspberry Pi (AArch64, ABIv1), a nightly from 2026-11-24 or later | `Synchr-<version>-aros-aarch64-abiv1-raspi.zip` |

The archives are not interchangeable. On older mainline and Pi nightlies,
use Synchr 0.2 revision 1. Synchr needs a working network
connection on AROS.

## Good to know

- Synchronising works both ways: deleting a file on one side deletes it
  on the other. With "Keep old versions" (on for new folders) the
  deleted file stays in `.stversions` on AROS.
- A folder is kept in step with one other device for now. Your other
  computers get it through that one, as described in the
  [guide](https://tomaszstaniak.github.io/aros-synchr/setup.html#more-computers).
- A folder holds up to 100,000 files.
- A name with a character that the system's character set has no place
  for (Japanese on a Polish system, for example) is not synchronised;
  `Data/engine.log` names it.
- Known issue: on AROS in QEMU with the e1000 network card, the whole
  system can stop while Synchr is transferring. The rtl8139 card works.
  Please report it if you see this on a real computer.

## Support and feedback

Reports, ideas and support for further work are welcome at
[Patreon](https://www.patreon.com/reperspective) and
[Ko-fi](https://ko-fi.com/enbewu).

## Building from source

Synchr is written in C, with a Zune window and OpenSSL for the encrypted
connections. Building and testing are described in
[docs/development.md](docs/development.md).

## Licence

MIT (see `LICENSE`). Two files derived from Syncthing are under the
Mozilla Public License 2.0, and the AROS programs include OpenSSL and
jitterentropy: see `NOTICE`.
