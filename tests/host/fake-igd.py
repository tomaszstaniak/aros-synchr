#!/usr/bin/env python3
"""A router for the UPnP host test (scripts/upnp-host-test.sh): answers an
SSDP M-SEARCH on 127.0.0.1:SSDP_PORT with a LOCATION on its own HTTP port,
serves a device description with a WANIPConnection service and answers
AddPortMapping (refusing the first port asked for once, error 718),
GetExternalIPAddress (203.0.113.7) and DeletePortMapping. Every SOAP call
is written to LOG as one line: ACTION NewExternalPort NewInternalPort
NewInternalClient."""
import re, socket, sys, threading
from http.server import BaseHTTPRequestHandler, HTTPServer

ssdp_port, http_port, log_path, refuse = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3], int(sys.argv[4])
refused = set()
DESC = """<?xml version="1.0"?><root xmlns="urn:schemas-upnp-org:device-1-0"><device>
<deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType><deviceList><device>
<deviceType>urn:schemas-upnp-org:device:WANDevice:1</deviceType><deviceList><device>
<deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType><serviceList><service>
<serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>
<serviceId>urn:upnp-org:serviceId:WANIPConn1</serviceId><controlURL>/ctl/IPConn</controlURL>
</service></serviceList></device></deviceList></device></deviceList></device></root>"""

def log(line):
    with open(log_path, "a") as f:
        f.write(line + "\n")

class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass
    def send(self, code, body):
        b = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", "text/xml")
        self.send_header("Content-Length", str(len(b)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(b)
    def do_GET(self):
        self.send(200, DESC) if self.path == "/desc.xml" else self.send(404, "")
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        action = self.headers.get("SOAPAction", "").strip('"').split("#")[-1]
        val = lambda k: (re.search("<%s>([^<]*)</%s>" % (k, k), body) or [None, ""])[1]
        log("%s %s %s %s" % (action, val("NewExternalPort"), val("NewInternalPort"), val("NewInternalClient")))
        env = '<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/"><s:Body>%s</s:Body></s:Envelope>'
        if action == "AddPortMapping":
            port = int(val("NewExternalPort") or 0)
            if port == refuse and port not in refused:
                refused.add(port)
                return self.send(500, env % "<s:Fault><detail><UPnPError><errorCode>718</errorCode>"
                                 "<errorDescription>ConflictInMappingEntry</errorDescription></UPnPError></detail></s:Fault>")
            return self.send(200, env % '<u:AddPortMappingResponse xmlns:u="x"/>')
        if action == "GetExternalIPAddress":
            return self.send(200, env % '<u:GetExternalIPAddressResponse xmlns:u="x"><NewExternalIPAddress>203.0.113.7'
                             '</NewExternalIPAddress></u:GetExternalIPAddressResponse>')
        if action == "DeletePortMapping":
            return self.send(200, env % '<u:DeletePortMappingResponse xmlns:u="x"/>')
        self.send(500, "")

def ssdp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", ssdp_port))
    while True:
        data, addr = s.recvfrom(2048)
        if b"M-SEARCH" in data and b"InternetGatewayDevice" in data:
            log("SEARCH")
            s.sendto(("HTTP/1.1 200 OK\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
                      "Location: http://127.0.0.1:%d/desc.xml\r\n\r\n" % http_port).encode(), addr)

threading.Thread(target=ssdp, daemon=True).start()
HTTPServer(("127.0.0.1", http_port), H).serve_forever()
