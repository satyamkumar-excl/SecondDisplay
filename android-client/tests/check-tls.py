"""Run the TLS loopback matrix against the JVM or the separate Android test APK."""
import argparse
import base64
import contextlib
import os
from pathlib import Path
import queue
import socket
import struct
import subprocess
import tempfile
import threading
import time

ANDROID = Path(__file__).resolve().parents[1]


def run(command, **kwargs):
    return subprocess.run(command, check=True, text=True, **kwargs)


def identity(directory, name, role):
    cert, key = (directory / f"{name}.{extension}" for extension in ("pem", "key"))
    run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
         "-subj", f"/CN=Second Display Test {role}", "-addext", "basicConstraints=critical,CA:FALSE",
         "-addext", "keyUsage=critical,digitalSignature", "-addext",
         f"extendedKeyUsage={role}Auth", "-keyout", key, "-out", cert],
        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    return cert, key


def encode(command):
    return base64.b64encode(subprocess.check_output(command)).decode("ascii")


def jvm_receiver(directory):
    lib = Path(os.environ["GRADLE_HOME"]) / "lib"
    stdlib = lib / "kotlin-stdlib-2.0.21.jar"
    jar = directory / "tls-tests.jar"
    sources = ANDROID / "src/main/java/dev/display/probe"
    run(["java", "-cp", f"{lib}/*", "org.jetbrains.kotlin.cli.jvm.K2JVMCompiler",
         "-no-stdlib", "-no-reflect", "-classpath", stdlib, "-d", jar,
         *(sources / f"{name}.kt" for name in ("SessionTransport", "Handshake", "VideoWire")),
         ANDROID / "tests/TlsLoopback.kt"])
    return ["java", "-cp", f"{jar}:{stdlib}", "dev.display.probe.TlsLoopbackKt"]


@contextlib.contextmanager
def receiver(command, identity_files, trusted_client, device_port):
    cert, key = identity_files
    server = encode(["openssl", "x509", "-in", cert, "-outform", "DER"])
    private_key = encode(["openssl", "pkcs8", "-topk8", "-nocrypt", "-in", key, "-outform", "DER"])
    client = encode(["openssl", "x509", "-in", trusted_client, "-outform", "DER"])
    prefix = "INSTRUMENTATION_STATUS: event="
    if device_port is not None:
        command = [*command, "-e", "port", str(device_port), "-e", "server", server,
                   "-e", "key", private_key, "-e", "client", client,
                   "dev.display.probe.tlstest/dev.display.probe.TlsInstrumentation"]
    else:
        command = [*command, "0", server, private_key, client]

    lines = []
    ready = queue.Queue()

    def collect(stream):
        for line in stream:
            line = line.rstrip()
            lines.append(line.removeprefix(prefix))
            if line.removeprefix(prefix).startswith("LISTENING "):
                ready.put(int(line.split()[-1]))
        ready.put(None)

    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as peer:
        reader = threading.Thread(target=collect, args=(peer.stdout,), daemon=True)
        reader.start()
        try:
            try:
                port = ready.get(timeout=10)
            except queue.Empty as error:
                raise AssertionError("TLS listener did not start\n" + "\n".join(lines)) from error
            assert port is not None, "\n".join(lines)
            yield port, lines
            code = peer.wait(timeout=10)
            reader.join()
            assert code == 0, "\n".join(lines)
            if device_port is not None:
                assert "INSTRUMENTATION_CODE: -1" in lines, "\n".join(lines)
        finally:
            if peer.poll() is None:
                peer.kill()


def connect_client(binary, port, trusted, identity_files):
    args = [binary, str(port), trusted, *identity_files]
    return subprocess.run(args, text=True, capture_output=True, timeout=8)


def check_case(name, command, device, binary, server, trusted, client, offered=(), raw=None):
    with receiver(command, server, client, 47992 if device else None) as (port, lines):
        if device:
            port = device
        if raw is None:
            result = connect_client(binary, port, trusted, offered)
            log = result.stdout + result.stderr
            if name == "valid mutual TLS":
                assert result.returncode == 0 and "SDOK verified" in log, log
            else:
                assert result.returncode == 5 and "TLS" in log, log
                assert "starting video protocol" not in log, log
        else:
            with socket.create_connection(("127.0.0.1", port), timeout=6) as peer:
                start = time.monotonic()
                if raw:
                    peer.sendall(raw)
                try:
                    reply = peer.recv(64)
                except ConnectionResetError:
                    reply = b""
                assert b"SDHA" not in reply
                if not raw:
                    assert not reply and 2.5 <= time.monotonic() - start < 6

    if name == "valid mutual TLS":
        assert "VIDEO_PARSER_ENTERED" in lines, lines
        assert any("SDOK sent: 1 frames" in line for line in lines), lines
    else:
        assert "VIDEO_PARSER_ENTERED" not in lines, lines
        assert any(line.startswith("TLS_REJECTED ") for line in lines), lines
        if raw == b"":
            assert "TLS_REJECTED TLS handshake deadline" in lines, lines
    print(f"PASS {name}", flush=True)


def stalled_server(binary, trusted, client):
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(6)
        port = listener.getsockname()[1]
        start = time.monotonic()
        with subprocess.Popen([binary, str(port), trusted, *client],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as sender:
            try:
                peer, _ = listener.accept()
                with peer:
                    output, _ = sender.communicate(timeout=7)
                assert sender.returncode == 5 and "TLS handshake: deadline exceeded" in output, output
                assert "starting video protocol" not in output, output
                assert 2.5 <= time.monotonic() - start < 7
            finally:
                if sender.poll() is None:
                    sender.kill()
    print("PASS stalled server handshake", flush=True)


def matrix(args, directory, device):
    server = identity(directory, "server", "server")
    wrong_server = identity(directory, "wrong-server", "server")
    client = identity(directory, "client", "client")
    wrong_client = identity(directory, "wrong-client", "client")
    command = ["adb", "shell", "am", "instrument", "-w", "-r"] if device else jvm_receiver(directory)
    for name, receiver_identity, offered, raw in (
        ("valid mutual TLS", server, client, None),
        ("missing client certificate", server, (), None),
        ("wrong client certificate", server, wrong_client, None),
        ("wrong server certificate", wrong_server, client, None),
        ("stalled client handshake", server, (), b""),
        ("plaintext client", server, (), struct.pack("!4s6H", b"SDSP", 2, 2000, 1200, 60, 1, 0)),
    ):
        check_case(name, command, device, args.client, receiver_identity, server[0], client[0], offered, raw)
    stalled_server(args.client, server[0], client)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path, help="path to the Linux tls-loopback-client executable")
    parser.add_argument("--device", action="store_true", help="use an ADB device with the TLS test APK installed")
    args = parser.parse_args()
    args.client = args.client.resolve()
    with tempfile.TemporaryDirectory(prefix="second-display-tls-") as directory:
        if args.device:
            output = run(["adb", "forward", "tcp:0", "tcp:47992"], capture_output=True).stdout.strip()
            port = int(output)
            try:
                matrix(args, Path(directory), port)
            finally:
                run(["adb", "forward", "--remove", f"tcp:{port}"])
        else:
            matrix(args, Path(directory), None)


if __name__ == "__main__":
    main()
