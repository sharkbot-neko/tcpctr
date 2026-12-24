#!/usr/bin/env python3
"""tcpctr host-side TCP client (Python 3, no external dependencies).

Usage:
  python tools/tcpctr_client.py 192.168.1.10
  python tools/tcpctr_client.py 192.168.1.10 -c "PROCS"
  python tools/tcpctr_client.py 192.168.1.10 -c "ATTACH 0x12345678"
  python tools/tcpctr_client.py 192.168.1.10 -f cheats.txt

Protocol: one command per line; response is "OK" or "ERR <code>", body lines,
and a terminating "." line.
"""

import argparse
import socket
import sys

DEFAULT_PORT = 50000


def recv_line(rfile):
    line = rfile.readline()
    if not line:
        raise EOFError("connection closed by 3DS")
    return line.rstrip("\r\n")


def read_response(rfile):
    first = recv_line(rfile)
    body = []
    while True:
        line = recv_line(rfile)
        if line == ".":
            break
        body.append(line)
    return first, body


def print_response(first, body):
    print(first)
    for line in body:
        print(line)
    return first == "OK" or first.startswith("OK ")


def send_lines(sock, rfile, lines):
    """Send ARLINES body lines followed by the terminating '.' line."""
    for line in lines:
        sock.sendall((line.rstrip("\r\n") + "\n").encode("utf-8"))
    sock.sendall(b".\n")
    return print_response(*read_response(rfile))


def main():
    ap = argparse.ArgumentParser(description="tcpctr 3DS TCP debugger client")
    ap.add_argument("host", help="3DS IP address")
    ap.add_argument("-p", "--port", type=int, default=DEFAULT_PORT,
                    help=f"TCP port (default: {DEFAULT_PORT})")
    ap.add_argument("-c", "--command", help="send a single command and exit")
    ap.add_argument("-f", "--ar-file",
                    help="send an AR codes file via ARLINES and exit")
    args = ap.parse_args()

    try:
        sock = socket.create_connection((args.host, args.port), timeout=10)
    except OSError as e:
        print(f"connect failed: {e}", file=sys.stderr)
        return 1

    with sock:
        sock.settimeout(None)
        rfile = sock.makefile("r", encoding="utf-8", errors="replace")

        try:
            if args.command is not None:
                sock.sendall((args.command + "\n").encode("utf-8"))
                ok = print_response(*read_response(rfile))
                return 0 if ok else 1

            if args.ar_file is not None:
                with open(args.ar_file, "r", encoding="utf-8") as f:
                    lines = [ln.strip() for ln in f
                             if ln.strip() and not ln.lstrip().startswith("#")]
                sock.sendall(b"ARLINES\n")
                ok = send_lines(sock, rfile, lines)
                return 0 if ok else 1

            print(f"Connected to {args.host}:{args.port}. Type HELP for commands, Ctrl-D to exit.")
            while True:
                try:
                    cmd = input("> ").strip()
                except EOFError:
                    break
                if not cmd:
                    continue
                if cmd.upper() == "QUIT":
                    break

                sock.sendall((cmd + "\n").encode("utf-8"))

                if cmd.split()[0].upper() == "ARLINES":
                    # Read multi-line code words until '.' and forward them verbatim.
                    while True:
                        try:
                            line = input("ARLINES> ").strip()
                        except EOFError:
                            return 0
                        sock.sendall((line + "\n").encode("utf-8"))
                        if line == ".":
                            break
                    print_response(*read_response(rfile))
                else:
                    print_response(*read_response(rfile))
        except (EOFError, OSError, BrokenPipeError) as e:
            print(f"connection error: {e}", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
