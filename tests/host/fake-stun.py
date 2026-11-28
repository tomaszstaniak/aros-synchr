#!/usr/bin/env python3
"""STUN servers for the host test (scripts/stun-host-test.sh): every
PORT=IP:MAPPEDPORT argument answers Binding requests on 127.0.0.1:PORT
with that XOR-MAPPED-ADDRESS; each request is written to LOG."""
import socket, struct, sys, threading
log_path = sys.argv[1]
def serve(port, ip, mport):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", port))
    while True:
        d, a = s.recvfrom(2048)
        if len(d) < 20 or d[0:2] != b"\x00\x01":
            continue
        with open(log_path, "a") as f:
            f.write("request %d from %s:%d\n" % (port, a[0], a[1]))
        cookie, tx = d[4:8], d[8:20]
        addr = bytes(x ^ y for x, y in zip(socket.inet_aton(ip), cookie))
        attr = struct.pack(">HHBBH", 0x20, 8, 0, 1, mport ^ 0x2112) + addr
        s.sendto(struct.pack(">HH", 0x0101, len(attr)) + cookie + tx + attr, a)
for spec in sys.argv[2:]:
    port, rest = spec.split("=")
    ip, mport = rest.split(":")
    threading.Thread(target=serve, args=(int(port), ip, int(mport)), daemon=True).start()
threading.Event().wait()
