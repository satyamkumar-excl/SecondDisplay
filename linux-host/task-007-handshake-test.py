"""Exercise the real portal sender against loopback peers that never accept."""
import socket
import struct
import subprocess
import time


def read_exact(stream, length):
    data = bytearray()
    while len(data) < length:
        chunk = stream.recv(length - len(data))
        if not chunk:
            raise RuntimeError("sender closed before completing the hello")
        data.extend(chunk)
    return bytes(data)


def run(case, expected):
    config = struct.pack("!4s6H", b"SDSP", 2, 2000, 1200, 60, 1, 0)
    with socket.socket() as server:
        server.bind(("127.0.0.1", 0))
        server.listen()
        server.settimeout(125)
        port = server.getsockname()[1]
        command = ["./build/host-probe", "virtual-stream-local", str(port), "--seconds", "2"]
        with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as host:
            try:
                peer, _ = server.accept()
                with peer:
                    peer.settimeout(6)
                    if read_exact(peer, len(config)) != config:
                        raise RuntimeError("wire hello mismatch")
                    start = time.monotonic()
                    if case == "reject":
                        peer.sendall(struct.pack("!4sHHI", b"SDHA", 2, 2, 0))
                    if case != "disconnect" and peer.recv(1):
                        raise RuntimeError("video sent before receiver acceptance")
                    elapsed = time.monotonic() - start
                text, _ = host.communicate(timeout=8)
            finally:
                if host.poll() is None:
                    host.kill()
                    host.communicate()
        print(f"{case}: elapsed={elapsed:.2f}s exit={host.returncode}\n{text}", end="", flush=True)
        if host.returncode != 5 or expected not in text or "Receiver accepted" in text or "Negotiated stream" in text:
            raise RuntimeError(f"unexpected outcome for {case}")
        if case == "timeout" and elapsed < 2.5:
            raise RuntimeError("sender did not wait for its handshake deadline")


run("reject", "receiver rejected stream configuration")
run("timeout", "receiver handshake: TCP I/O deadline exceeded")
run("disconnect", "receiver handshake: unexpected TCP EOF")
print("Pre-stream rejection, timeout, and disconnect passed.")
