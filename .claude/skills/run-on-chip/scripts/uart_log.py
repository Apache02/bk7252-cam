#!/usr/bin/env python3
"""Logs a UART into a file, one line per UART line, prefixed with seconds since start.

usage: uart_log.py PORT LOG FIFO

Lines written to FIFO are sent to the chip, with LF turned into CR, so a shell command
can be typed while the log runs: printf 'reboot\\n' > FIFO. On start it sends Ctrl+C to
clear the shell's line.
"""
import os
import select
import sys
import time

import serial

port, log_path, fifo = sys.argv[1:4]
if not os.path.exists(fifo):
    os.mkfifo(fifo)
fifo_fd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)

uart = serial.Serial(port, 115200, timeout=0.1)
# Ctrl+C drops whatever the shell holds from an earlier terminal, such as half an escape
# sequence, which would swallow the start of the first command.
uart.write(b'\x03')
log = open(log_path, 'a', buffering=1)
start = time.time()
partial = b''

while True:
    data = uart.read(4096)
    if data:
        partial += data
        while b'\n' in partial:
            line, partial = partial.split(b'\n', 1)
            log.write('%9.3f %s\n' % (time.time() - start, line.rstrip(b'\r').decode('latin1')))

    ready, _, _ = select.select([fifo_fd], [], [], 0)
    if ready:
        try:
            command = os.read(fifo_fd, 4096)
            if command:
                uart.write(command.replace(b'\n', b'\r'))
        except BlockingIOError:
            pass
