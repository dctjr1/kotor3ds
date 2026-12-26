#!/usr/bin/env python3
"""
serve_qr.py — Local Wi-Fi HTTP Server & FBI QR Code Generator for New 3DS.
Use this on your home PC to beam cooked KotOR files or local .3dsx/.cia builds
to your New 3DS over local Wi-Fi via FBI -> Remote Install -> Scan QR Code.
"""

import argparse
import functools
import http.server
import os
import socket
import sys


def detect_lan_ip() -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def print_qr(url: str) -> None:
    try:
        import qrcode  # type: ignore

        qr = qrcode.QRCode(border=2)
        qr.add_data(url)
        qr.make(fit=True)
        qr.print_ascii(invert=True)
    except ImportError:
        print("(Tip: run `pip install qrcode` to render an ASCII QR code directly in the terminal)")


def main() -> int:
    parser = argparse.ArgumentParser(description="Serve a file over LAN Wi-Fi with an FBI QR code for New 3DS.")
    parser.add_argument("file", help="Path to .3dsx, .cia, or .zip file to serve")
    parser.add_argument("--port", type=int, default=8335, help="TCP port (default: 8335)")
    args = parser.parse_args()

    target = os.path.abspath(args.file)
    if not os.path.isfile(target):
        print(f"Error: file not found: {target}", file=sys.stderr)
        return 1

    directory = os.path.dirname(target)
    filename = os.path.basename(target)
    lan_ip = detect_lan_ip()
    url = f"http://{lan_ip}:{args.port}/{filename}"

    print(f"\nServing {filename} on your local Wi-Fi:")
    print(f"  URL: {url}\n")
    print("On your New 3DS: Open FBI -> Remote Install -> Scan QR Code:\n")
    print_qr(url)
    print("\nPress Ctrl+C to stop server.")

    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=directory)
    with http.server.ThreadingHTTPServer(("0.0.0.0", args.port), handler) as httpd:
        try:
            httpd.serve_forever()
        except KeyboardInterrupt:
            print("\nStopped.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
