"""sv.searchip stand-in: answers the satellite's UDP broadcast on 30500 with the terminal's address (argv[1])."""
import socket, sys
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
s.bind(("", 30500))
while True:
    data, addr = s.recvfrom(4096)
    print("search from", addr, flush=True)
    s.sendto(sys.argv[1].encode() + b"\n", addr)
