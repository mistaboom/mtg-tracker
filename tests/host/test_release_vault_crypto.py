import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import vault_crypto as vault


def pem(key, fmt=serialization.PrivateFormat.PKCS8):
    return key.private_bytes(serialization.Encoding.PEM, fmt, serialization.NoEncryption())


class VaultCrypto(unittest.TestCase):
    source = "ab" * 20
    data = b"synthetic private archive\x00" + bytes(range(256))

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.recipient = self.root / "vault_public.txt"
        self.key = vault.derive_key(pem(ec.generate_private_key(ec.SECP256R1())))
        self.recipient.write_text(vault.public_key(self.key) + "\n", encoding="ascii")
        for context in (patch.object(vault, "PUBLIC_FILE", self.recipient),
                        patch.dict(os.environ, {"VAULT_KEY": self.key})):
            context.start()
            self.addCleanup(context.stop)

    def test_recovery_vector(self):
        # Scalar 1 exercises all 31 leading zero bytes. Pin the public half so
        # accidental changes to recovery would fail before stranding archives.
        signer = ec.derive_private_key(1, ec.SECP256R1())
        key = vault.derive_key(pem(signer))
        self.assertEqual(key, vault.derive_key(pem(signer, serialization.PrivateFormat.TraditionalOpenSSL).decode()))
        self.assertEqual(vault.public_key(key), "b661db8355b9ad7427c35082a1b71effdd16ed58eedfc998fd720715c8ba5a62")
        for invalid in (b"invalid", pem(ec.generate_private_key(ec.SECP384R1()))):
            with self.assertRaises(ValueError):
                vault.derive_key(invalid)

    def test_round_trip_and_fresh_envelopes(self):
        for kind in ("unsigned", "signed"):
            with patch.dict(os.environ, clear=True):
                first, second = [vault.encrypt(kind, 12, self.source, self.data) for _ in range(2)]
            self.assertTrue(first.startswith(b"MTGVAULT1"))
            self.assertNotIn(self.data, first)
            a, b = (vault.HEADER.unpack_from(data) for data in (first, second))
            self.assertNotEqual(a[-2], b[-2])
            self.assertNotEqual(a[-1], b[-1])
            for package in (first, second):
                self.assertEqual(vault.decrypt(kind, "12", self.source, package), self.data)

    def test_metadata_and_tampering(self):
        args = ("signed", 12, self.source)
        package = vault.encrypt(*args, self.data)
        for offset in range(len(package)):
            damaged = bytearray(package)
            damaged[offset] ^= 1
            with self.assertRaises(ValueError):
                vault.decrypt(*args, bytes(damaged))
        for damaged in (b"", package[:vault.HEADER.size], package[:-1], package + b"x"):
            with self.assertRaises(ValueError):
                vault.decrypt(*args, damaged)
        for changed in (("unsigned", 12, self.source), ("signed", 13, self.source), ("signed", 12, "c" * 40)):
            with self.assertRaises(ValueError):
                vault.decrypt(*changed, package)
            # Even changing the clear header to agree with the caller must fail.
            header = vault.HEADER.pack(*vault._metadata(*changed), *vault.HEADER.unpack_from(package)[-2:])
            with self.assertRaisesRegex(ValueError, "authentication"):
                vault.decrypt(*changed, header + package[vault.HEADER.size:])
        for invalid in (("other", 12, self.source), ("signed", "012", self.source),
                        ("signed", 0, self.source), ("signed", 2**32, self.source), ("signed", 12, "short")):
            with self.assertRaises(ValueError):
                vault.encrypt(*invalid, self.data)

    def test_recipient_must_match(self):
        args = ("signed", 12, self.source)
        package = vault.encrypt(*args, self.data)
        other = os.urandom(32).hex()
        for invalid in ("", "invalid", other):
            with patch.dict(os.environ, VAULT_KEY=invalid), self.assertRaises(ValueError):
                vault.decrypt(*args, package)
        self.recipient.write_text(vault.public_key(other))
        with self.assertRaisesRegex(ValueError, "pinned recipient"):
            vault.decrypt(*args, package)
        with patch.dict(os.environ, VAULT_KEY=other), self.assertRaisesRegex(ValueError, "authentication"):
            vault.decrypt(*args, package)
        self.recipient.write_text("00" * 32)
        with self.assertRaises(ValueError):
            vault.encrypt(*args, self.data)

    def test_cli_authenticates_before_writing(self):
        script = shutil.copy(vault.__file__, self.root)
        (self.root / "input").write_bytes(self.data)

        def run(action, src, dest, ok, key=None):
            result = subprocess.run([sys.executable, script, action, "unsigned", "12", self.source, src, dest],
                                    cwd=self.root, env={} if key is None else {"VAULT_KEY": key},
                                    capture_output=True)
            self.assertEqual(result.returncode == 0, ok)
            for stream in (result.stdout, result.stderr):
                self.assertNotIn(self.key.encode(), stream)
                self.assertNotIn(self.data, stream)

        run("encrypt", "input", "sealed", True)
        run("decrypt", "sealed", "out", False)
        out = self.root / "out"
        self.assertFalse(out.exists())
        (self.root / "damaged").write_bytes((self.root / "sealed").read_bytes()[:-1])
        run("decrypt", "damaged", "out", False, self.key)
        self.assertFalse(out.exists())
        run("decrypt", "sealed", "out", True, self.key)
        self.assertEqual(out.read_bytes(), self.data)
        self.assertEqual(out.stat().st_mode & 0o077, 0)
        run("encrypt", "input", "out", False)
        self.assertEqual(out.read_bytes(), self.data)


if __name__ == "__main__":
    unittest.main()
