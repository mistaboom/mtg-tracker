"""Exercise the firmware HTTP reader on loopback with a temporary TLS CA.

Usage: https_fixture.py DRIVER OLD_MANIFEST OLD_BIN NEW_MANIFEST NEW_BIN
The firmware signatures are independent of the server's throwaway TLS key.
"""

from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import ssl
import struct
import subprocess
import sys
import tempfile
import threading

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID


GITHUB = "github.com"
CDN = "release-assets.githubusercontent.com"
RELEASES = "/mistaboom/mtg-tracker/releases"
BAD_CERTS = ("wrong_host", "expired", "untrusted")
BAD_REDIRECTS = {
    "downgrade": f"http://{CDN}/asset",
    "bad_host": f"https://{CDN}.invalid/asset",
    "userinfo": f"https://{GITHUB}@{CDN}/asset",
    "port": f"https://{CDN}:8443/asset",
    "oversize_url": f"https://{CDN}/" + "x" * 4096,
    "back_to_latest": f"https://{GITHUB}{RELEASES}/latest/download/tracker.bin",
}
CASES = (
    "success", "decline", "replaced_signature", "chunked", "simultaneous", "peer_first", "handoff",
    "empty", "empty_redirect", "current", "bad_tag", "wrong_repo", "other_repo",
    *BAD_REDIRECTS, "loop", *BAD_CERTS, "corrupt", "truncated", "extra",
    "disconnect", "bad_signature", "wrong_board", "wrong_version",
    "long_manifest", "short_manifest", "missing_end", "ambiguous_length",
    "factory_plan", "factory_image", "overflow_tag", "missing_asset",
)


def certificates(directory):
    now = datetime.now(timezone.utc)
    pem = serialization.Encoding.PEM

    def issue(name, authority=None, expired=False):
        key = ec.generate_private_key(ec.SECP256R1())
        subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, name)])
        issuer, signer = (authority[0].subject, authority[1]) if authority else (subject, key)
        builder = (x509.CertificateBuilder().subject_name(subject).issuer_name(issuer)
                   .public_key(key.public_key()).serial_number(x509.random_serial_number())
                   .not_valid_before(now - timedelta(days=2))
                   .not_valid_after(now + timedelta(days=-1 if expired else 1))
                   .add_extension(x509.BasicConstraints(ca=not authority, path_length=None), True))
        if authority:
            builder = builder.add_extension(x509.SubjectAlternativeName([x509.DNSName(name)]), False)
        return builder.sign(signer, hashes.SHA256()), key

    ca = issue("loopback fixture")
    trust = directory / "ca.pem"
    trust.write_bytes(ca[0].public_bytes(pem))

    def server(name, authority=ca, expired=False):
        cert, key = issue(name, authority, expired)
        path = directory / "server.pem"
        path.write_bytes(cert.public_bytes(pem) + key.private_bytes(
            pem, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(path)
        path.unlink()
        return context

    return trust, {GITHUB: server(GITHUB), CDN: server(CDN), "wrong_host": server(GITHUB),
                   "expired": server(CDN, expired=True), "untrusted": server(CDN, issue("other"))}


def changed(data, index):
    result = bytearray(data)
    result[index] ^= 1
    return bytes(result)


def version(manifest):
    return struct.unpack_from("<I", manifest, 4)[0]


def plan(case, old_manifest, old_bin, new_manifest, new_bin):
    # Check every request, including order and count. No factory paths,
    # unapproved hosts, duplicate downloads or second latest lookups.
    manifest = new_manifest.read_bytes()
    number = version(manifest)
    if case == "current":
        manifest = old_manifest.read_bytes()
        number = version(manifest)
    if case == "wrong_version":
        number += 1
    tag = f"v{number}"
    destination = f"https://{GITHUB}{RELEASES}/tag/{tag}"
    if case == "bad_tag":
        destination += "-rc1"
    if case == "overflow_tag":
        destination = f"https://{GITHUB}{RELEASES}/tag/v4294967296"
    if case == "empty_redirect":
        destination = f"https://{GITHUB}{RELEASES}"
    if case == "wrong_repo":
        destination = destination.replace("/mistaboom/", "/another-owner/")
    if case == "other_repo":
        destination = destination.replace("/mtg-tracker/", "/mtg-tracker-other/")
    yield GITHUB, RELEASES + "/latest", 404 if case == "empty" else destination
    if case in ("empty", "empty_redirect", "bad_tag", "wrong_repo", "other_repo", "overflow_tag"):
        return

    # A check stops after the first manifest. Approval re-fetches the
    # pinned manifest and must reject a replacement before requesting bytes.
    for step, name in enumerate(("tracker.manifest", "tracker.manifest", "tracker.bin")):
        # A long, opaque query must survive the redirect unchanged.
        path = f"/asset/{name}?sig=mock%2Bvalue%3D&padding=" + "x" * 640
        url = f"https://{CDN}{path}"
        if case == "missing_asset" and name == "tracker.bin":
            yield GITHUB, f"{RELEASES}/download/{tag}/{name}", 404
            return
        yield GITHUB, f"{RELEASES}/download/{tag}/{name}", BAD_REDIRECTS.get(case, url)
        if case in BAD_REDIRECTS or case in BAD_CERTS:
            return
        if case == "loop":
            for _ in range(3):
                yield CDN, path, url
            return
        if case == "chunked":
            yield CDN, path, f"{url}&next=1"
            path += "&next=1"
        if name == "tracker.manifest":
            if case == "factory_plan":
                manifest = b'{"builds":[{"parts":[]}]}'.ljust(144)
            if case == "wrong_board":
                signed = new_manifest.with_name("wrong_board.manifest")
                manifest = signed.read_bytes() if signed.exists() else changed(manifest, 12)
            if case == "wrong_descriptor":
                manifest = new_manifest.with_name("wrong_descriptor.manifest").read_bytes()
            if case == "bad_signature":
                manifest = changed(manifest, -1)
            if case == "long_manifest":
                manifest += b"x"
            if case == "short_manifest":
                manifest = manifest[:-1]
            if step and case == "replaced_signature":
                manifest = changed(manifest, -1)
            if step and case == "replaced_image":
                # A valid signature for this version but a different digest.
                manifest = new_manifest.with_name("wrong_descriptor.manifest").read_bytes()
            yield CDN, path, manifest
            if case in ("decline", "current", "wrong_board", "bad_signature", "long_manifest",
                        "short_manifest", "wrong_version", "factory_plan"):
                return
            if step and case in ("peer_first", "replaced_signature", "replaced_image"):
                return
        else:
            image = (old_bin if case == "wrong_descriptor" else new_bin).read_bytes()
            yield CDN, path, changed(image, -1) if case == "corrupt" else image


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    timeout = 5

    def log_message(self, *args):
        pass  # Keep URLs, query strings and headers out of test output.

    def do_GET(self):
        self.close_connection = True
        server = self.server
        case = server.case
        index = len(server.requests)
        host = self.headers.get("Host")
        server.requests.append((host, self.path))
        if any(name in self.headers for name in ("Authorization", "Cookie", "Proxy-Authorization")):
            server.errors.append("unexpected credential header")
        if index and (host, self.path) == (GITHUB, RELEASES + "/latest"):
            # Publication changes immediately after the first discovery.
            self.redirect(f"https://{GITHUB}{RELEASES}/tag/v4294967295")
            return
        if index >= len(server.plan) or server.plan[index][:2] != (host, self.path):
            self.send_error(404)
            return
        response = server.plan[index][2]
        if isinstance(response, int):
            self.send_error(response)
        elif isinstance(response, str):
            self.redirect(response)
        else:
            try:
                self.asset(case, response, self.path.startswith("/asset/tracker.bin?"))
            except (ConnectionError, ssl.SSLError):
                # The reader may reject headers or abandon an in-flight handoff.
                pass

    def redirect(self, location):
        self.send_response(302)
        if self.server.case == "empty_redirect":
            # Duplicate Date invalidates only this optional time sample.
            self.send_header("Date", "Thu, 01 Jan 2026 00:00:00 GMT")
        # GitHub redirects can carry large unrelated policy headers.
        self.send_header("X-Long-Unrelated-Header-Name-For-Fragment-Handling", "ignored")
        self.send_header("Content-Security-Policy", "default-src " + "https://example.invalid " * 250)
        self.send_header("Location", location)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def asset(self, case, data, binary):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        if binary and case == "factory_image":
            # A merged factory response at the application URL must be
            # rejected from its length, before even its first batch is fed.
            self.send_header("Content-Length", str(16 * 1024 * 1024))
            self.end_headers()
            self.wfile.write(bytes(8192))
            return
        if case == "chunked" or (binary and case in ("missing_end", "extra", "ambiguous_length")):
            if case == "ambiguous_length":
                self.send_header("Content-Length", str(len(data)))
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for i in range(0, len(data), 3049):
                chunk = data[i:i + 3049]
                self.wfile.write(f"{len(chunk):x}\r\n".encode() + chunk + b"\r\n")
            if case == "extra":
                self.wfile.write(b"1\r\nx\r\n")
            if case != "missing_end":
                self.wfile.write(b"0\r\n\r\n")
        else:
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            if binary and case == "disconnect":
                self.wfile.write(data[:len(data) // 2])
                return  # Abrupt transport loss, without a TLS close alert.
            self.wfile.write(data[:-1] if binary and case == "truncated" else data)
        self.connection.unwrap()


def run(case, driver, files, trust, contexts):
    with HTTPServer(("127.0.0.1", 0), Handler) as server:
        server.case = case
        server.requests, server.errors, names = [], [], []
        server.plan = list(plan(case, *files))

        def sni(sock, host, _context):
            names.append(host)
            if host not in (GITHUB, CDN):
                return ssl.ALERT_DESCRIPTION_UNRECOGNIZED_NAME
            sock.context = contexts[case if host == CDN and case in BAD_CERTS else host]

        contexts[GITHUB].sni_callback = sni
        server.socket = contexts[GITHUB].wrap_socket(server.socket, server_side=True)
        thread = threading.Thread(target=server.serve_forever, args=(0.01,), daemon=True)
        thread.start()
        try:
            subprocess.run([driver, case, trust, str(server.server_port), *files],
                           check=True, timeout=60)
        finally:
            server.shutdown()
            thread.join()
            contexts[GITHUB].sni_callback = None

        expected = [(host, path) for host, path, _ in server.plan]
        if case == "loop" and 2 <= len(server.requests) <= len(expected):
            expected = expected[:len(server.requests)]  # Early loop detection is fine.
        assert not server.errors, (case, server.errors)
        assert server.requests == expected, (case, "unexpected HTTP requests", len(server.requests))
        assert names == [host for host, _ in expected] + ([CDN] if case in BAD_CERTS else []), (
            case, "unexpected TLS destinations")
        print(f"HTTPS fixture passed {case}", flush=True)


if __name__ == "__main__":
    driver, *paths = sys.argv[1:]
    files = list(map(Path, paths))
    cases = list(CASES)
    if files[2].with_name("wrong_descriptor.manifest").exists():
        cases.extend(("wrong_descriptor", "replaced_image"))
    with tempfile.TemporaryDirectory() as temp:
        trust, contexts = certificates(Path(temp))
        for case in cases:
            run(case, driver, files, trust, contexts)
