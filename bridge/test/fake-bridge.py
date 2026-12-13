#!/usr/bin/env python3
"""Stand-in for ftdi-bridge with one fake FT230X that echoes what is
written to it. Speaks protocol.h, so ftd2xx64.dll can be tested under Wine
without a MaxxECU plugged in.

    python3 -I fake-bridge.py [port]      (default 9728)
"""
import socket
import struct
import sys
import threading
import time

REQ = struct.Struct("<6I")
RESP = struct.Struct("<5I")
INFO = struct.Struct("<I16s64s")
OK, INVALID_HANDLE, NOT_FOUND, INVALID_PARAMETER = 0, 1, 2, 6
HANDLE = 0x100

state = {"open": False, "rx": bytearray(), "read_ms": 0, "latency": 16, "log": []}
cond = threading.Condition()


def info():
    return INFO.pack(0x21, b"MX000001", b"MaxxECU")


def read(want):
    deadline = time.monotonic() + state["read_ms"] / 1000 if state["read_ms"] else None
    with cond:
        while len(state["rx"]) < want:
            left = None if deadline is None else deadline - time.monotonic()
            if left is not None and left <= 0:
                break
            cond.wait(left if left is not None else 1.0)
        got = bytes(state["rx"][:want])
        del state["rx"][:want]
        return got


def handle(op, h, a0, a1, a2, data):
    """Returns (status, val0, val1, val2, payload)."""
    if op == 1:
        return OK, 1, 0, 0, b""
    if op == 2:
        return (OK, 1 if state["open"] else 0, 9, 0x04039728, info()) if a0 == 0 else (NOT_FOUND, 0, 0, 0, b"")
    if op == 3:
        if a0 != 0:
            return NOT_FOUND, 0, 0, 0, b""
        state["open"] = True
        return OK, HANDLE, 0, 0, b""
    if h != HANDLE or not state["open"]:
        return INVALID_HANDLE, 0, 0, 0, b""
    if op == 4:
        state["open"] = False
    elif op == 5:
        return OK, 0, 0, 0, read(a0)
    elif op == 6:
        with cond:
            state["rx"] += data
            cond.notify_all()
        return OK, len(data), 0, 0, b""
    elif op == 9 and a0 & 1:
        with cond:
            state["rx"].clear()
    elif op == 10:
        state["read_ms"] = a0
    elif op == 11:
        with cond:
            return OK, len(state["rx"]), 0, 0, b""
    elif op == 12:
        return OK, 0, 9, 0x04039728, info()
    elif op == 13:
        state["latency"] = a0
    elif op == 14:
        return OK, state["latency"], 0, 0, b""
    elif op == 17:
        return OK, 0x6030, 0, 0, b""   # CTS, DSR; THRE, TEMT
    elif op > 22:
        return INVALID_PARAMETER, 0, 0, 0, b""
    return OK, 0, 0, 0, b""


def recv_all(conn, n):
    buf = b""
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            raise ConnectionError
        buf += chunk
    return buf


def serve(conn):
    try:
        while True:
            op, h, a0, a1, a2, ln = REQ.unpack(recv_all(conn, REQ.size))
            data = recv_all(conn, ln) if ln else b""
            st, v0, v1, v2, payload = handle(op, h, a0, a1, a2, data)
            if op not in (11, 17):
                print(f"op {op} h={h:x} args {a0} {a1} {a2} len {ln} -> {st}", flush=True)
            conn.sendall(RESP.pack(st, v0, v1, v2, len(payload)) + payload)
    except (ConnectionError, OSError):
        pass
    finally:
        conn.close()


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 9728
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(8)
    print(f"fake-bridge: listening on 127.0.0.1:{port}", flush=True)
    while True:
        conn, _ = srv.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        threading.Thread(target=serve, args=(conn,), daemon=True).start()


if __name__ == "__main__":
    main()
