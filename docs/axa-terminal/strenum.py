"""sv.strenum stand-in: numbers each satellite (1, 2, ...) by the key it sends to UDP 30600; kept in argv[1]."""
import socket, sys
path = sys.argv[1]
try:
    sn = dict(l.split(" ", 1) for l in open(path).read().splitlines() if " " in l)
except OSError:
    sn = {}
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("", 30600))
while True:
    data, addr = s.recvfrom(65536)
    key = data.decode("latin-1").strip()
    if key not in sn:
        sn[key] = str(len(sn) + 1)
        open(path, "w").write("".join(f"{k} {v}\n" for k, v in sn.items()))
    print("strenum", addr, repr(key), "->", sn[key], flush=True)
    s.sendto(sn[key].encode(), addr)
