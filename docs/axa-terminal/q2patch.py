"""Patch the CWorkerThread::StartService spin-wait out of AxA's q2 daemons (in place).

StartService queues a socket on an idle worker, then spins until the worker's status leaves IDLE. On a
multi-core machine the worker can serve the connection and go back to IDLE before the spinner looks, so the
accept thread spins forever and no other connection is ever served. The patch returns right after queueing;
a worker with a job still queued reports busy, so the caller picks another worker.
"""
import re, sys

# mov ebx,[esp+0xc]; jmp <check>; call sched_yield; <check>: mov eax,ebx; call GetStatus; cmp eax,1; je <yield>; mov eax,1
PAT = re.compile(rb"\x8b\x5c\x24\x0c\xeb\x05\xe8....\x8b\xc3\xe8....\x83\xf8\x01\x74\xef\xb8\x01\x00\x00\x00", re.S)

for path in sys.argv[1:]:
    b = bytearray(open(path, "rb").read())
    hits = list(PAT.finditer(b))
    if len(hits) != 1:
        print(f"{path}: {len(hits)} matches, not patched")
        continue
    jmp = hits[0].start() + 4
    b[jmp + 1] = 0x11  # jmp to the "mov eax,1; ret" after the loop
    open(path, "wb").write(b)
    print(f"{path}: patched at file offset {jmp:#x}")
