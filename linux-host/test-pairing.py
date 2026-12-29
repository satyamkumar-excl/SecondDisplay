import contextlib
from datetime import datetime, timedelta, timezone
import os
from pathlib import Path
import select
import socket
import subprocess
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID

import usb_pairing

ANDROID = Path(__file__).resolve().parents[1] / "android-client"


def new_identity(name):
    key = ec.generate_private_key(ec.SECP256R1())
    subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, name)])
    now = datetime.now(timezone.utc)
    cert = (x509.CertificateBuilder().subject_name(subject).issuer_name(subject)
            .public_key(key.public_key()).serial_number(x509.random_serial_number())
            .not_valid_before(now - timedelta(minutes=1)).not_valid_after(now + timedelta(minutes=10))
            .sign(key, hashes.SHA256()))
    return (cert.public_bytes(serialization.Encoding.DER),
            cert.public_bytes(serialization.Encoding.PEM) + key.private_bytes(
                serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()),
            key.private_bytes(serialization.Encoding.DER, serialization.PrivateFormat.PKCS8,
                              serialization.NoEncryption()))


class PairingChecks(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="second-display-pairing-tests-")
        cls.addClassCleanup(cls.tmp.cleanup)
        directory = Path(cls.tmp.name)
        cls.linux, cls.credentials, _ = new_identity("Linux")
        cls.tablet, _, android_key = new_identity("Tablet")
        cls.cert_path, cls.key_path = directory / "tablet.der", directory / "tablet-key.der"
        cls.cert_path.write_bytes(cls.tablet)
        cls.key_path.write_bytes(android_key)
        lib = Path(os.environ["GRADLE_HOME"]) / "lib"
        stdlib = lib / "kotlin-stdlib-2.0.21.jar"
        kotlin = directory / "pairing.jar"
        subprocess.run(["java", "-cp", f"{lib}/*", "org.jetbrains.kotlin.cli.jvm.K2JVMCompiler",
                        "-no-stdlib", "-no-reflect", "-classpath", stdlib, "-d", kotlin,
                        ANDROID / "src/main/java/dev/display/probe/UsbPairing.kt",
                        ANDROID / "tests/PairingChecks.kt"], check=True)
        cls.server = ["java", "-cp", f"{kotlin}:{stdlib}", "dev.display.probe.PairingChecksKt",
                      cls.cert_path, cls.key_path]

    @contextlib.contextmanager
    def run_server(self, mode):
        with subprocess.Popen([*self.server, mode], stdout=subprocess.PIPE, text=True) as server:
            try:
                ready, _, _ = select.select([server.stdout], [], [], 5)
                self.assertTrue(ready, "Pairing test server did not start")
                with socket.create_connection(("127.0.0.1", int(server.stdout.readline())), timeout=3) as sock:
                    yield sock, server
            finally:
                if server.poll() is None:
                    server.kill()

    def exchange(self, mode="approve", *, approve=True, credentials=None, cancel=False, expires=5):
        pairing = usb_pairing.UsbPairing()
        seen, saved = [], []
        def show(linux, tablet):
            seen.append((linux, tablet))
            if cancel:
                pairing.cancel()
            elif approve:
                pairing.approved.set()

        with self.run_server(mode) as (sock, server):
            failure = None
            try:
                pairing.exchange(sock, self.linux, credentials or self.credentials, show,
                                 time.monotonic() + expires, saved.append)
            except (OSError, RuntimeError, EOFError, ValueError) as error:
                failure = error
                sock.close()
            output, _ = server.communicate(timeout=6)
        expected = (usb_pairing.fingerprint(self.linux), usb_pairing.fingerprint(self.tablet))
        self.assertEqual(seen, [expected])
        self.assertIn("FINGERPRINTS " + " ".join(expected), output)
        return saved, output, failure

    def test_both_approve_and_mutually_authenticate(self):
        saved, output, failure = self.exchange()
        self.assertIsNone(failure)
        self.assertEqual(saved, [self.tablet])
        self.assertIn("SAVED " + usb_pairing.fingerprint(self.linux), output)

    def expect_rejected(self, *args, **kwargs):
        saved, output, failure = self.exchange(*args, **kwargs)
        self.assertIsNotNone(failure)
        self.assertFalse(saved)
        self.assertNotIn("SAVED ", output)
        self.assertIn("REJECTED ", output)

    def test_mismatched_certificate(self):
        _, credentials, _ = new_identity("Different Linux certificate")
        self.expect_rejected(credentials=credentials)

    def test_linux_cancel(self):
        self.expect_rejected(cancel=True)

    def test_tablet_declines(self):
        self.expect_rejected("decline")

    def test_missing_linux_approval(self):
        self.expect_rejected(approve=False, expires=1)

    def test_tablet_approval_expires(self):
        self.expect_rejected("timeout")

    def test_linux_waits_for_tablet_to_start_listening(self):
        pairing = usb_pairing.UsbPairing()
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            port = listener.getsockname()[1]
            timer = threading.Timer(0.35, listener.listen)
            timer.start()
            try:
                with patch.object(usb_pairing, "PORT", port), patch.object(pairing, "exchange") as exchange:
                    pairing.run("lo", "127.0.0.1", self.linux, self.credentials, lambda *_: None)
                    exchange.assert_called_once()
            finally:
                timer.cancel()
                timer.join()

    def test_linux_wait_can_expire_or_be_cancelled(self):
        with socket.socket() as unlistened:
            unlistened.bind(("127.0.0.1", 0))
            port = unlistened.getsockname()[1]
            with patch.object(usb_pairing, "PORT", port), patch.object(usb_pairing, "WINDOW", 0.5):
                pairing = usb_pairing.UsbPairing()
                with self.assertRaisesRegex(usb_pairing.PairingFailure, "did not start pairing"):
                    pairing.run("lo", "127.0.0.1", self.linux, self.credentials, lambda *_: None)
                timer = threading.Timer(0.1, pairing.cancel)
                timer.start()
                try:
                    with self.assertRaisesRegex(usb_pairing.PairingFailure, "cancelled"):
                        pairing.run("lo", "127.0.0.1", self.linux, self.credentials, lambda *_: None)
                finally:
                    timer.cancel()
                    timer.join()

    def test_forget_removes_persisted_trust(self):
        with tempfile.TemporaryDirectory() as directory, patch.dict(os.environ, {"XDG_DATA_HOME": directory}):
            self.assertFalse(usb_pairing.peer_path().exists())
            usb_pairing.save_peer(self.tablet)
            with self.assertRaises(FileExistsError):
                usb_pairing.save_peer(self.linux)
            self.assertEqual(usb_pairing.peer_path().read_bytes(), self.tablet)
            self.assertEqual(usb_pairing.peer_path().stat().st_mode & 0o777, 0o600)
            usb_pairing.forget_peer()
            self.assertFalse(usb_pairing.peer_path().exists())


if __name__ == "__main__":
    unittest.main()
