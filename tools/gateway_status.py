#!/usr/bin/env python3
"""Query one snapshot through the project's existing 12-byte framed TCP protocol."""

import argparse
import json
import socket
import struct
import sys


def receive_exact(connection, count):
    data = bytearray()
    while len(data) < count:
        part = connection.recv(count - len(data))
        if not part:
            raise RuntimeError("connection closed before a complete response")
        data.extend(part)
    return bytes(data)


def query(host, port):
    with socket.create_connection((host, port), timeout=3) as connection:
        connection.sendall(struct.pack(">IHHI", 0, 1, 10, 1))
        length, version, kind, request_id = struct.unpack(">IHHI", receive_exact(connection, 12))
        if version != 1 or request_id != 1 or length > 65536:
            raise RuntimeError("unexpected response header")
        result = json.loads(receive_exact(connection, length).decode())
        if kind != 11:
            raise RuntimeError("status request failed: {}".format(result))
        return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9007)
    args = parser.parse_args()
    try:
        print(json.dumps(query(args.host, args.port), ensure_ascii=False, indent=2))
        return 0
    except (OSError, ValueError, RuntimeError) as error:
        print("status query failed: {}".format(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
