#!/usr/bin/env python3
"""Runs shell commands on the chip over its telnet console and prints the output.

usage: telnet.py HOST COMMAND [COMMAND...]

Every telnet option the chip offers is refused, so the output is plain text. Each
command gets 1.5 s to answer.
"""
import socket
import sys
import time

IAC, WILL, WONT, DO, DONT = 255, 251, 252, 253, 254

conn = socket.create_connection((sys.argv[1], 23), timeout=3)


def read(seconds):
    data = b''
    end = time.time() + seconds
    while time.time() < end:
        try:
            chunk = conn.recv(4096)
            if not chunk:
                break
            data += chunk
        except socket.timeout:
            break

    text = b''
    i = 0
    while i < len(data):
        if data[i] == IAC and i + 2 < len(data) and data[i + 1] in (WILL, WONT, DO, DONT):
            refusal = {DO: WONT, WILL: DONT}.get(data[i + 1])
            if refusal:
                conn.sendall(bytes([IAC, refusal, data[i + 2]]))
            i += 3
            continue
        text += data[i:i + 1]
        i += 1
    return text.decode('latin1')


print(read(1.5), end='')
for command in sys.argv[2:]:
    conn.sendall(command.encode() + b'\r\n')
    print(read(1.5), end='')
