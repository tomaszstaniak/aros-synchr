Synchr @VERSION@ (@TARGET@)

Keeps drawers on this AROS computer the same as folders on your other
computers that run Syncthing (https://syncthing.net). A file added,
changed or deleted on one side appears on the other.

Synchr speaks Syncthing's own protocol: nothing else has to be installed
on the other computer. It is not made by the Syncthing project.


Installing

Unpack the archive where you want the program (UnZip on AROS, or any
unzip tool on another computer, then copy the drawer over). It makes a
drawer Synchr; nothing is written anywhere else until you ask for it.


Getting started

Start Synchr first, then do the rest on the other computer: no Device ID
has to be typed on AROS.

1. Double-click Synchr. The first start takes a moment: it makes this
   computer's own Device ID, shown at the top of the window.

2. On the other computer, in Syncthing: Add Remote Device. On the same
   network this computer may be listed under the nearby devices: pick
   it. Otherwise type the Device ID shown at the top of the Synchr window
   (capital or small letters and the dashes do not matter). Save.

3. In Synchr, under "Waiting for your answer": the other computer asks
   to connect. Add, then OK (the name is filled in).

4. On the other computer, share a folder with this device (the folder's
   Edit window, Sharing). In Synchr the folder is offered under "Waiting
   for your answer": Add, choose the drawer on AROS that should hold it,
   OK. The drawer is made if it is not there.

Ignore under "Waiting for your answer" stops a device or folder from
asking again.

The other way round works too: Add device in Synchr with the other
computer's Device ID (in Syncthing: Actions, Show ID), and Add folder
with the folder's ID (in Syncthing: the folder's Edit window).

If Syncthing was told about this computer while Synchr was not running,
it may wait up to half an hour before it looks again; restarting
Syncthing makes it look at once.

The lists show what is happening: Connected, Up to date, files received
and deleted. Pause / resume stops one folder for a while; Read again now
looks for changes at once (otherwise every minute).

Double-click a device or a folder (or use Edit device, Change folder) to
change it.


Kinds of folder, old versions, ignored files

In the folder's window, Kind:

- Send and receive (the default): changes go both ways.
- Send only: changes made here go to the other computer; its changes
  are not taken here. For a copy of your AROS work kept elsewhere.
- Receive only: the other computer's changes come here; changes made
  here are not sent. When the other computer later changes a file that
  was also changed here, its version wins and yours is kept next to it
  as a conflict copy.

Keep old versions (ticked for a new folder): when the other computer
changes or deletes a file, the version that was here is moved into the
drawer .stversions inside the folder, named like
Letter~20261207-142500.txt. The last 5 versions of each file are kept.
Delete them by hand when they are no longer needed. .stversions is not
synchronised.

Ignored files: a text file .stignore in the folder lists names that are
neither sent nor taken, one pattern per line, as in Syncthing:

    *.bak          every .bak file, in any drawer
    /Cache         the drawer Cache at the top of the folder
    // a comment

* stands for any part of a name, ** also for drawers in between,
! in front of a pattern keeps that name after all (the first pattern
that fits decides). Capital and small letters do not matter on AROS.
.stignore itself is not synchronised; each computer has its own. The
change is used at the next look for changes (Read again now: at once).


File names

Names with letters outside ASCII (Polish, German, French and other
letters) work: Synchr writes them in the system's character set, which
Locale prefs set (ENV:CHARSET; ISO-8859-2 for Polish). A name with a
character that set has no place for (Japanese on a Polish system, for
example) is not synchronised; Data/engine.log names it. Two names that
differ only in capital and small letters cannot both be kept on AROS:
the second one is not synchronised.


Finding and reaching the other computer

With "Use Syncthing's public servers" ticked (the default), Synchr works
like Syncthing: it tells Syncthing's global discovery servers where this
computer can be reached, looks up the other computers there, and when
they cannot connect directly (a router in between), the connection goes
through one of Syncthing's public relays. The relay passes the data on
without being able to read it: both computers check each other's Device
ID and encrypt everything between them. The answers of these servers
are not trusted for anything else.

Synchr also waits for connections on port 22000 (TCP and QUIC over UDP,
over IPv4 and, where the system has it, IPv6), and announces itself on
the local network, so the other computer can connect to it. If the
router allows it (UPnP), Synchr asks it to pass port 22000 through, and
it finds its address as seen from outside for QUIC (STUN), so that
computers elsewhere can often connect directly instead of through a
relay.

Untick the box to use only the local network and typed addresses.


Closing the window

Closing the window does not stop synchronising. Start Synchr again to see
the window. To stop synchronising: menu Project, Stop synchronising and
quit.

Start with the system (in the window) makes synchronising start when the
computer starts, without opening the window. It puts the icon
Synchr.info in SYS:WBStartup.


What it does not do yet

- A folder is shared with one other computer. Your other computers get
  it through that one, as Syncthing passes folders on.
- A folder holds up to 100,000 files.
- Links and other special files are not synchronised.

When the same file was changed on both sides, the other side's version is
kept next to it as a conflict copy (name.sync-conflict-...), as Syncthing
does.

Known issue: on AROS in QEMU with the e1000 network card, the whole
system can stop while Synchr is connecting or transferring. The rtl8139
card works. Please report it if you see this on a real computer.


Files

Everything Synchr keeps is in the drawer Data next to it: this computer's
identity (key.pem, cert.pem: keep them, they are its Device ID), the list
of devices and folders (engine.conf), what it knows about each folder
(state-*.txt) and a log (engine.log, at most two files of 400 KB).
SynchrEngine is the part that synchronises; the window starts and stops
it.


Removing it

Switch off Start with the system first (or delete Synchr.info from
SYS:WBStartup), choose Stop synchronising and quit, then delete the
drawer. Your synchronised drawers are not touched.


Problems

When something goes wrong, the file Data/engine.log says what happened;
please send it with a report, and say which system you ran Synchr on.


Support and feedback

Reports, ideas and support for further work are welcome at
https://www.patreon.com/reperspective and https://ko-fi.com/enbewu


Licences

Synchr is MIT-licensed (LICENSE.txt). SynchrEngine contains OpenSSL
(Apache License 2.0) and jitterentropy (BSD-3-Clause); one part derived
from Syncthing is under the Mozilla Public License 2.0. Details in
NOTICE.txt.

The icon of the Synchr drawer is the drawer of Gorilla, the default icon
set of AROS (images/IconSets/Gorilla in
https://github.com/aros-development-team/AROS), with a small mark added.
That picture alone is under the GNU General Public License 2.0, in
Gorilla-drawer-GPL-2.0.txt; both layers are in the source repository.


Requirements

@REQUIRES@
A running network (TCP/IP stack) and rexxsyslib.library, as installed
with the system.
