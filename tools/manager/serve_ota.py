"""Serve only a private Pectin feed on a selected local IPv4 interface."""
import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import ipaddress
from pathlib import Path
import re
import shutil

NETWORKS = tuple(map(ipaddress.ip_network, ("127.0.0.0/8", "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")))


def local(address):
    return any(ipaddress.ip_address(address) in network for network in NETWORKS)


class Feed(BaseHTTPRequestHandler):
    def do_GET(self):
        if not local(self.client_address[0]) or not re.fullmatch(r"/(manifest\.json|[a-f0-9]{64})", self.path):
            return self.send_error(404)
        file = self.server.folder / self.path[1:]
        if not file.is_file() or file.is_symlink():
            return self.send_error(404)
        manifest = file.name == "manifest.json"
        with file.open("rb") as body:
            if not manifest and hashlib.file_digest(body, "sha256").hexdigest() != file.name:
                return self.send_error(409)
            body.seek(0)
            self.send_response(200)
            self.send_header("Content-Type", "application/json" if manifest else "application/octet-stream")
            self.send_header("Content-Length", str(file.stat().st_size))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            shutil.copyfileobj(body, self.wfile)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--bind", required=True, type=ipaddress.IPv4Address)
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    if not local(args.bind) or not (args.folder / "manifest.json").is_file():
        parser.error("Choose one local IPv4 address and a prepared private feed.")
    with ThreadingHTTPServer((str(args.bind), args.port), Feed) as server:
        server.folder = args.folder.resolve(strict=True)
        print(f"Manager → Settings → Kernel & Metal server   http://{args.bind}:{server.server_port}/", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
