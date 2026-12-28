#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""A stand-in for "wex-components --oobe-coordinator" that loses answers, for scripts/setup-slow-check.sh. Usage:
oobe-fake-coordinator.py SOCKET LOST. One component, whose packages can be downloaded for review; the first LOST questions about
the download get no answer, then it is half done for good."""
import os
import socket
import sys

path, lost = sys.argv[1], int(sys.argv[2])
ROW = '\t'.join(['corefonts', 'Core Fonts', 'Somebody', 'Fonts for the check', '4 MB', '0', '0', '0', '', 'R:1000000:0'])
if os.path.exists(path):
    os.unlink(path)
server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
server.bind(path)
server.listen(8)
while True:
    client = server.accept()[0]
    with client:
        request = client.makefile('r').readline().split()
        command = request[0] if request else ''
        if command == 'GET_COMPONENTS':
            answer = 'OK\n' + ROW
        elif command == 'REVIEW_INFO':
            answer = 'OK 1000000 11 0'
        elif command == 'START_REVIEW':
            answer = 'OK review_corefonts_' + '0' * 32 + ' STARTED'
        elif command == 'QUERY_REVIEW' and lost > 0:
            lost -= 1
            continue
        elif command == 'QUERY_REVIEW':
            answer = 'STATUS RUNNING 500000 1000000'
        else:
            answer = 'ERR no'
        client.sendall((answer + '\n').encode())
