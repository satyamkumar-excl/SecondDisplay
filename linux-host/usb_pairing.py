"""Explicit USB pairing for the GTK launcher."""
import errno
import hashlib
import json
import os
from pathlib import Path
import socket
import ssl
import struct
import tempfile
import threading
import time

PORT = 47993
WINDOW = 45
MAGIC = b"SDP1"
APPROVE = b"A"
FINISH = b"SDPF"
RETRYABLE_CONNECT_ERRORS = {errno.ECONNREFUSED, errno.ETIMEDOUT, errno.EHOSTUNREACH, errno.ENETUNREACH}


class PairingFailure(RuntimeError):
    """A pairing failure with a message safe to display."""


def user_error(error):
    if isinstance(error, PairingFailure):
        return str(error)
    if isinstance(error, ssl.SSLCertVerificationError):
        return "The tablet’s certificate could not be verified. Compare both fingerprints and try again."
    if isinstance(error, (ssl.SSLEOFError, EOFError, ConnectionError)):
        return "The tablet ended pairing. Check the message on the tablet and try again."
    if isinstance(error, ssl.SSLError):
        return "Could not verify the tablet securely. Check both fingerprints and try again."
    if isinstance(error, TimeoutError):
        return "Pairing timed out. Start again and approve on both devices."
    if isinstance(error, FileExistsError):
        return "Forget the saved tablet before pairing again."
    if isinstance(error, ValueError):
        return "The tablet sent invalid pairing information. Check that both apps are up to date."
    return "Could not pair. Check the connection and try again."



def fingerprint(der):
    return hashlib.sha256(der).digest().hex(":").upper()


def peer_path():
    return Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local/share") / "second-display" / "tablet.der"


def save_peer(der, path=None):
    path = path or peer_path()
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as file:
        pending = Path(file.name)
        try:
            file.write(der)
            file.flush()
            os.fsync(file.fileno())
            os.link(pending, path)
        finally:
            pending.unlink(missing_ok=True)


def forget_peer():
    peer_path().unlink(missing_ok=True)


def identity(cancellable):
    from datetime import datetime, timedelta, timezone

    import gi
    gi.require_version("Secret", "1")
    from gi.repository import Secret
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.x509.oid import NameOID

    schema = Secret.Schema.new("dev.seconddisp.Host.Identity", Secret.SchemaFlags.NONE,
                               {"identity": Secret.SchemaAttributeType.STRING})
    attributes = {"identity": "usb-pairing-v1"}
    stored = Secret.password_lookup_sync(schema, attributes, cancellable)
    if stored is None:
        key = ec.generate_private_key(ec.SECP256R1())
        subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "Second Display Linux")])
        now = datetime.now(timezone.utc)
        cert = (x509.CertificateBuilder().subject_name(subject).issuer_name(subject)
                .public_key(key.public_key()).serial_number(x509.random_serial_number())
                .not_valid_before(now - timedelta(days=1)).not_valid_after(now + timedelta(days=3650))
                .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
                .sign(key, hashes.SHA256()))
        stored = json.dumps({
            "key": key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                     serialization.NoEncryption()).decode("ascii"),
            "certificate": cert.public_bytes(serialization.Encoding.PEM).decode("ascii"),
        })
        if not Secret.password_store_sync(schema, attributes, Secret.COLLECTION_DEFAULT,
                                          "Second Display Linux identity", stored, cancellable):
            raise RuntimeError("Could not save the identity in the desktop keyring.")
    pem = json.loads(stored)
    return ssl.PEM_cert_to_DER_cert(pem["certificate"]), (pem["certificate"] + pem["key"]).encode("ascii")


def authenticated_socket(raw, peer, credentials):
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.check_hostname = False
    context.load_verify_locations(cadata=ssl.DER_cert_to_PEM_cert(peer))
    # SSLContext takes a path. Use a Linux memory-backed descriptor, never a key file on disk.
    with os.fdopen(os.memfd_create("second-display-identity"), "wb") as file:
        file.write(credentials)
        file.flush()
        context.load_cert_chain(f"/proc/self/fd/{file.fileno()}")
    return context.wrap_socket(raw, do_handshake_on_connect=False)


def remaining(deadline):
    seconds = deadline - time.monotonic()
    if seconds <= 0:
        raise TimeoutError("Pairing expired.")
    return seconds


def read_exact(sock, size, deadline):
    data = bytearray()
    while len(data) < size:
        sock.settimeout(remaining(deadline))
        part = sock.recv(size - len(data))
        if not part:
            raise EOFError("The other device disconnected.")
        data.extend(part)
    return bytes(data)


class UsbPairing:
    def __init__(self):
        self.deadline = time.monotonic() + WINDOW
        self.approved = threading.Event()
        self.cancelled = threading.Event()
        self.lock = threading.Lock()
        self.connection = None

    def cancel(self):
        with self.lock:
            self.cancelled.set()
            if self.connection is not None:
                try:
                    self.connection.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass

    def check(self, deadline):
        if self.cancelled.is_set():
            raise PairingFailure("Pairing cancelled.")
        return remaining(deadline)

    def exchange(self, raw, der, credentials, show, deadline, save=save_peer, verify=lambda: None):
        with self.lock:
            self.check(deadline)
            self.connection = raw
        try:
            exchange_deadline = min(deadline, time.monotonic() + 3)
            raw.settimeout(self.check(exchange_deadline))
            raw.sendall(MAGIC + struct.pack("!H", len(der)) + der)
            header = read_exact(raw, 6, exchange_deadline)
            size = struct.unpack("!H", header[4:])[0]
            if header[:4] != MAGIC or not 1 <= size <= 8192:
                raise ValueError("Invalid USB pairing certificate message.")
            peer = read_exact(raw, size, exchange_deadline)
            # Validate the presented X.509 certificate before asking for approval.
            from cryptography import x509
            from cryptography.hazmat.primitives.serialization import Encoding
            if x509.load_der_x509_certificate(peer).public_bytes(Encoding.DER) != peer:
                raise ValueError("Invalid pairing certificate encoding.")
            show(fingerprint(der), fingerprint(peer))

            sent = received = False
            while not (sent and received):
                verify()
                raw.settimeout(min(self.check(deadline), 0.2))
                if not sent and self.approved.is_set():
                    raw.sendall(APPROVE)
                    sent = True
                    if received:
                        break
                try:
                    value = raw.recv(1)
                except socket.timeout:
                    continue
                if value != APPROVE or received:
                    raise PairingFailure("The tablet cancelled pairing or disconnected.")
                received = True

            tls_deadline = min(deadline, time.monotonic() + 3)
            with self.lock:
                self.check(tls_deadline)
                secure = authenticated_socket(raw, peer, credentials)
                self.connection = secure
            with secure:
                secure.settimeout(self.check(tls_deadline))
                secure.do_handshake()
                if secure.getpeercert(binary_form=True) != peer:
                    raise ssl.SSLError("Tablet certificate changed during pairing.")
                secure.settimeout(self.check(tls_deadline))
                secure.sendall(FINISH)
                if read_exact(secure, len(FINISH), tls_deadline) != FINISH:
                    raise ssl.SSLError("Invalid authenticated pairing confirmation.")
                with self.lock:
                    secure.settimeout(self.check(tls_deadline))
                    secure.sendall(FINISH)
                    self.check(deadline)
                    verify()
                    save(peer)
        finally:
            with self.lock:
                self.connection = None

    def run(self, interface, address, der, credentials, show, save=save_peer, source=None):
        deadline = self.deadline = time.monotonic() + WINDOW
        index = socket.if_nametoindex(interface)

        def verify():
            try:
                if socket.if_nametoindex(interface) == index:
                    return
            except OSError:
                pass
            raise PairingFailure("The connection changed. Reconnect and try again.")

        while True:
            if self.cancelled.is_set():
                raise PairingFailure("Pairing cancelled.")
            if time.monotonic() >= deadline:
                raise PairingFailure("The tablet did not start pairing in time. Open Second Display and tap Pair new device.")
            verify()
            # Each connection attempt owns a fresh socket. Once accepted, never retry a failed exchange.
            with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as raw:
                raw.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, interface.encode() + b"\0")
                with self.lock:
                    self.check(deadline)
                    self.connection = raw
                try:
                    raw.settimeout(min(self.check(deadline), 0.5))
                    if source:
                        raw.bind((source, 0))
                    raw.connect((address, PORT))
                except OSError as error:
                    if not self.cancelled.is_set() and not (
                        isinstance(error, TimeoutError) or error.errno in RETRYABLE_CONNECT_ERRORS
                    ):
                        raise
                else:
                    self.exchange(raw, der, credentials, show, deadline, save=save, verify=verify)
                    return
                finally:
                    with self.lock:
                        self.connection = None
            self.cancelled.wait(min(0.25, max(0, deadline - time.monotonic())))
