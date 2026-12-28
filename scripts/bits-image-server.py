#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""The web server for scripts/bits_image_probe.c (docs/BITS.md, "On an installed machine").

Every address ending in ?1 to ?9 is a file whose content the probe knows. It is sent slowly, with ranges, and each request is shown.
Run it outside of the machine that loses its power. With --cert and --key it speaks HTTPS."""
import argparse
import http.server
import re
import ssl
import time


def content(number, start, size):
    return bytes((n * 7 + n // 251 + number * 13) & 255 for n in range(start, start + size))


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *args):
        pass

    def do_HEAD(self):
        self.answer(False)

    def do_GET(self):
        self.answer(True)

    def answer(self, body):
        requested = self.headers.get('Range')
        print(time.strftime('%H:%M:%S'), self.command, self.path, 'Range: ' + requested if requested else '', flush=True)
        number = re.search(r'\?([1-9])$', self.path)
        total = args.size * 1000000
        if not number:
            self.send_response(404)
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        start, end = 0, total
        ranged = re.fullmatch(r'bytes=(\d+)-(\d*)', requested or '')
        if ranged:
            start = int(ranged[1])
            end = min(int(ranged[2]) + 1 if ranged[2] else total, total)
            if start >= end:
                self.send_response(416)
                self.send_header('Content-Range', f'bytes */{total}')
                self.send_header('Content-Length', '0')
                self.end_headers()
                return
        self.send_response(206 if ranged else 200)
        if ranged:
            self.send_header('Content-Range', f'bytes {start}-{end - 1}/{total}')
        self.send_header('Accept-Ranges', 'bytes')
        self.send_header('Content-Length', str(end - start))
        self.send_header('Last-Modified', 'Wed, 01 Jan 2020 00:00:00 GMT')
        self.end_headers()
        if not body:
            return
        part = max(args.rate * 1000 // 10, 1)
        try:
            for pos in range(start, end, part):
                self.wfile.write(content(int(number[1]), pos, min(part, end - pos)))
                time.sleep(0.1)
        except OSError:
            print(time.strftime('%H:%M:%S'), 'the connection of', self.path, 'is gone', flush=True)


parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument('port', type=int)
parser.add_argument('--address', default='0.0.0.0')
parser.add_argument('--size', type=int, default=40, help='of each file, in millions of bytes (40)')
parser.add_argument('--rate', type=int, default=1000, help='thousands of bytes a second (1000)')
parser.add_argument('--cert')
parser.add_argument('--key')
args = parser.parse_args()
server = http.server.ThreadingHTTPServer((args.address, args.port), Handler)
if args.cert:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(args.cert, args.key)
    server.socket = context.wrap_socket(server.socket, server_side=True)
server.serve_forever()
