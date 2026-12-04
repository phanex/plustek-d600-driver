#!/usr/bin/env python3
"""
Local cross-platform (Linux & Windows) HTTP/HTTPS mock receiver for Plustek D600 ESP32-S3.
Accepts chunked POST streams, validates optional auth token, saves raw .bin, and decodes via driver/d600_image.py.
Honors X-D600-Mode-Id, X-D600-Side (front/back/duplex), and X-D600-Color (color/gray/bw).
"""

import argparse
import datetime
import http.server
import os
import ssl
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
DECODER = os.path.join(ROOT, "driver", "d600_image.py")

MODE_FLAGS = {
    "0": [],
    "1": ["--duplex"],
    "2": ["--600dpi"],
    "3": ["--gray"],
    "4": ["--duplex", "--gray"],
    "5": ["--duplex", "--600dpi"],
    "6": ["--duplex", "--600dpi", "--gray"],
}


def read_chunked_body(rfile):
    data = bytearray()
    while True:
        line = rfile.readline()
        if not line:
            break
        line_str = line.decode("ascii", errors="replace").strip()
        if not line_str:
            continue
        semi = line_str.find(";")
        if semi >= 0:
            line_str = line_str[:semi]
        chunk_len = int(line_str, 16)
        if chunk_len == 0:
            while True:
                tr = rfile.readline()
                if not tr or tr in (b"\r\n", b"\n"):
                    break
            break
        remaining = chunk_len
        while remaining > 0:
            piece = rfile.read(remaining)
            if not piece:
                raise EOFError("Unexpected EOF in chunked body")
            data.extend(piece)
            remaining -= len(piece)
        rfile.read(2)
    return bytes(data)


class ReceiverHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    out_dir = "scans"
    auth_header = None
    auth_token = None
    auto_decode = True

    def do_POST(self):
        if self.auth_token:
            hdr_name = self.auth_header or "Authorization"
            got = self.headers.get(hdr_name, "")
            if got != self.auth_token:
                body = b'{"error":"unauthorized"}'
                self.send_response(401)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                print(f"[!] Rejected unauthorized request ({hdr_name} mismatch)")
                return

        te = self.headers.get("Transfer-Encoding", "").lower()
        if "chunked" in te:
            raw = read_chunked_body(self.rfile)
        else:
            clen = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(clen) if clen > 0 else b""

        os.makedirs(self.out_dir, exist_ok=True)
        ts = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
        mode_id = self.headers.get("X-D600-Mode-Id", "0").strip()
        mode_name = self.headers.get("X-D600-Mode", "unknown").strip()
        side = self.headers.get("X-D600-Side", "").strip().lower()
        color = self.headers.get("X-D600-Color", "").strip().lower()

        stem = f"scan_{ts}_m{mode_id}"
        bin_path = os.path.join(self.out_dir, f"{stem}.bin")
        png_path = os.path.join(self.out_dir, f"{stem}.png")

        with open(bin_path, "wb") as f:
            f.write(raw)

        print(f"[+] Received {len(raw):,} B | Mode={mode_id} ({mode_name}) side={side or '-'} color={color or '-'} -> {bin_path}")

        if self.auto_decode and os.path.exists(DECODER) and len(raw) > 0:
            flags = list(MODE_FLAGS.get(mode_id, []))
            if color == "bw" and "--bw" not in flags:
                flags.append("--bw")
            cmd = [sys.executable, DECODER, bin_path, png_path, *flags]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode == 0:
                print(res.stdout.strip())
                if "--duplex" in flags and side in ("front", "back"):
                    front_p = os.path.join(self.out_dir, f"{stem}_front.png")
                    rear_p = os.path.join(self.out_dir, f"{stem}_rear.png")
                    drop_p = rear_p if side == "front" else front_p
                    if os.path.exists(drop_p):
                        os.remove(drop_p)
            else:
                print(f"[!] Decoder error ({res.returncode}): {res.stderr.strip() or res.stdout.strip()}")

        resp = f'{{"ok":true,"bytes":{len(raw)},"file":"{os.path.basename(bin_path)}"}}'.encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(resp)))
        self.end_headers()
        self.wfile.write(resp)

    def do_GET(self):
        if self.auth_token:
            hdr_name = self.auth_header or "Authorization"
            got = self.headers.get(hdr_name, "")
            if got != self.auth_token:
                resp = b'{"status":"unauthorized"}'
                self.send_response(401)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(resp)))
                self.end_headers()
                self.wfile.write(resp)
                return
        resp = b'{"status":"ready","service":"d600-mock-receiver"}'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(resp)))
        self.end_headers()
        self.wfile.write(resp)


def main():
    parser = argparse.ArgumentParser(description="Local HTTP/HTTPS mock receiver for Plustek D600 ESP32-S3")
    parser.add_argument("--host", default="0.0.0.0", help="Bind address (default 0.0.0.0)")
    parser.add_argument("--port", type=int, default=8080, help="Listen port (default 8080)")
    parser.add_argument("--out-dir", default=os.path.join(ROOT, "scans"), help="Output directory for raw & PNG scans")
    parser.add_argument("--auth-header", default="Authorization", help="Expected auth header name")
    parser.add_argument("--token", default=None, help="Expected auth header value (e.g. 'Bearer secret')")
    parser.add_argument("--cert", default=None, help="TLS certificate PEM (enables HTTPS)")
    parser.add_argument("--key", default=None, help="TLS private key PEM")
    parser.add_argument("--no-decode", action="store_true", help="Save raw .bin only without running d600_image.py")
    args = parser.parse_args()

    ReceiverHandler.out_dir = args.out_dir
    ReceiverHandler.auth_header = args.auth_header
    ReceiverHandler.auth_token = args.token
    ReceiverHandler.auto_decode = not args.no_decode

    srv = http.server.ThreadingHTTPServer((args.host, args.port), ReceiverHandler)
    scheme = "http"
    if args.cert and args.key:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(certfile=args.cert, keyfile=args.key)
        srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
        scheme = "https"

    print(f"[*] D600 Mock Receiver listening on {scheme}://{args.host}:{args.port}/upload -> {args.out_dir}")
    if args.token:
        print(f"[*] Requiring header {args.auth_header}: {args.token}")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\n[*] Stopped.")


if __name__ == "__main__":
    main()
