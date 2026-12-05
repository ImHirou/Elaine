#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What the probes need of the machine they run on, where Windows has no way that Linux has.

On Linux a server's console is a FIFO: compare.py makes its standard input one and hands the probes
its path, and whoever has the path types on the console. Windows has no such file - a named pipe is
one writer's - so there the process that started a server keeps its standard input as a pipe and
relays what is sent to a socket on 127.0.0.1 (ConsoleRelay), and a console's "path" is the address
of that socket. Linux keeps the FIFO; MC_WINDOWS_WAYS=1 runs the relay there (tests/integration/plat.py).

    tools/vanilla/host.py --selftest    # the relay, by itself: frames whole and in order

Java is found once, by tools/mcgen: the JDK the distribution installs on Linux, as before; a JDK of
the version the jar needs wherever it is on Windows.
"""
from __future__ import annotations

import secrets
import socket
import struct
import subprocess
import sys
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "integration"))
import plat  # noqa: E402

RELAY = plat.AS_WINDOWS   # consoles are relays, not FIFOs


def java(on_linux: str) -> str:
    """The `java` a vanilla server is run with."""
    if not plat.WINDOWS:
        return on_linux
    sys.path.insert(0, str(ROOT / "tools" / "mcgen"))
    import mcgen
    return mcgen.find_tool("java", 25)


def java_flags() -> list[str]:
    """What a JVM is started with besides: nothing on Linux; on Windows what makes it write as one on
    Linux does (tools/mcgen/mcgen.py, JAVA_FLAGS)."""
    if not plat.WINDOWS:
        return []
    sys.path.insert(0, str(ROOT / "tools" / "mcgen"))
    import mcgen
    return list(mcgen.JAVA_FLAGS)


class ConsoleRelay:
    """Types on a process's console - its standard input, a pipe this object's owner made - for
    whoever connects: `.address` is what a console's path is elsewhere. A connection says the
    address's token first (anything else on that port is dropped), then sends frames, each a length
    and bytes; a frame is written to the console in one piece, as one write to a FIFO is - a command
    and the mark behind it are read by one loop of the server (tools/vanilla/pace.py)."""

    def __init__(self, stdin):
        self.stdin = stdin
        self.lock = threading.Lock()
        self.token = secrets.token_hex(8)
        self.sock = socket.socket()
        if plat.WINDOWS:   # (there SO_REUSEADDR is the default danger, not a help)
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(16)
        self.address = f"tcp:127.0.0.1:{self.sock.getsockname()[1]}:{self.token}"
        threading.Thread(target=self._accept, daemon=True).start()

    def write(self, data: bytes) -> None:
        """Type as the owner."""
        with self.lock:
            try:
                self.stdin.write(data)
                self.stdin.flush()
            except (OSError, ValueError):   # the process is gone: what was typed is typed to nobody
                pass

    def _accept(self) -> None:
        while True:
            try:
                conn, _ = self.sock.accept()
            except OSError:                 # closed
                return
            threading.Thread(target=self._serve, args=(conn,), daemon=True).start()

    def _serve(self, conn: socket.socket) -> None:
        with conn:
            known = False
            while True:
                head = _exactly(conn, 2)
                frame = _exactly(conn, struct.unpack(">H", head)[0]) if head else None
                if frame is None:
                    return
                if not known:
                    if frame != self.token.encode():
                        return
                    known = True
                    continue
                self.write(frame)

    def close(self) -> None:
        self.sock.close()


def _exactly(conn: socket.socket, n: int) -> bytes | None:
    data = b""
    while len(data) < n:
        try:
            more = conn.recv(n - len(data))
        except OSError:
            return None
        if not more:
            return None
        data += more
    return data


class _Writer:
    def __init__(self, address: str):
        _, host, port, token = address.split(":")
        self.sock = socket.create_connection((host, int(port)), timeout=30)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.write(token.encode())

    def write(self, data: bytes) -> None:
        self.sock.sendall(struct.pack(">H", len(data)) + data)

    def write_line(self, line: str) -> None:
        self.write(line.encode() + b"\n")

    def close(self) -> None:
        """Leave once everything sent has been typed: the relay closes its end when it has read ours."""
        try:
            self.sock.shutdown(socket.SHUT_WR)
            while self.sock.recv(4096):
                pass
        except OSError:
            pass
        self.sock.close()


def console_writer(address: str) -> _Writer:
    """Whoever types on the console at `address` (a ConsoleRelay's)."""
    return _Writer(address)


def selftest() -> int:
    """A process that says back what it reads, three writers at once: every frame arrives whole, and
    each writer's in the order it sent them."""
    child = subprocess.Popen([sys.executable, "-c", "import sys\nfor line in sys.stdin.buffer:\n    sys.stdout.buffer.write(line)\n"],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    relay = ConsoleRelay(child.stdin)
    count = 300

    def send(who: int) -> None:
        writer = console_writer(relay.address)
        for i in range(count):
            writer.write(f"{who} {i} first\n{who} {i} second\n".encode())
        writer.close()

    threads = [threading.Thread(target=send, args=(who,)) for who in range(3)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    relay.write(b"owner\n")
    stranger = socket.create_connection(("127.0.0.1", int(relay.address.split(":")[2])))
    stranger.sendall(struct.pack(">H", 5) + b"wrong" + struct.pack(">H", 6) + b"typed\n")
    stranger.close()
    relay.close()
    child.stdin.close()
    lines = child.stdout.read().decode().splitlines()
    child.wait()
    seen = {who: [] for who in range(3)}
    for a, b in zip(lines[:-1:2], lines[1:-1:2]):
        who, i, part = a.split()
        assert part == "first" and b == f"{who} {i} second", f"a frame came apart: {a!r} then {b!r}"
        seen[int(who)].append(int(i))
    assert all(seen[who] == list(range(count)) for who in seen), "frames of one writer out of order, or lost"
    assert lines[-1] == "owner" and "typed" not in lines, "the owner's line is not the last, or a stranger typed"
    print(f"host: the relay typed {len(lines)} lines, every frame whole and in order")
    return 0


if __name__ == "__main__":
    sys.exit(selftest() if sys.argv[1:] == ["--selftest"] else print(__doc__) or 2)
