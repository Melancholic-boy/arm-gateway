#!/usr/bin/env python3
"""Local teaching fixture: FC03, Unit 1, two fixed holding registers.

Not a complete Modbus device implementation. Temperature/humidity values
are invented fixture data. Single-client service with a receive timeout.
"""

import argparse
import socketserver
import struct


REGISTERS = (253, 604)
UNIT_ID = 1


def response_pdu(request: bytes) -> bytes:
    function = request[0]
    if function != 3:
        return bytes((function | 0x80, 1))  # Illegal function.
    if len(request) != 5:
        return b"\x83\x03"  # Illegal data value.
    start, count = struct.unpack(">HH", request[1:])
    if not 1 <= count <= 125:
        return b"\x83\x03"
    if start + count > len(REGISTERS):
        return b"\x83\x02"  # Illegal data address.
    values = REGISTERS[start:start + count]
    return bytes((3, 2 * count)) + struct.pack(">" + "H" * count, *values)


class DeviceHandler(socketserver.StreamRequestHandler):
    timeout = 3.0

    def handle(self) -> None:
        try:
            while True:
                # Buffered read waits for the full MBAP header or EOF.
                header = self.rfile.read(7)
                if not header:
                    return
                if len(header) != 7:
                    return
                transaction, protocol, length, unit = struct.unpack(">HHHB", header)
                # Length includes Unit ID and PDU; PDU is at most 253 bytes.
                if protocol != 0 or not 2 <= length <= 254 or unit != UNIT_ID:
                    print("Closed: invalid MBAP or unsupported Unit ID", flush=True)
                    return
                request = self.rfile.read(length - 1)
                if len(request) != length - 1:
                    return
                if self.server.silent:
                    # 收到请求但不回包；等待客户端的响应超时关闭连接。
                    self.rfile.read(1)
                    return
                reply = response_pdu(request)
                packet = struct.pack(">HHHB", transaction, 0, len(reply) + 1, unit) + reply
                self.wfile.write(packet)
        except OSError as error:
            print("Connection ended: {}".format(error), flush=True)


class DeviceServer(socketserver.TCPServer):
    allow_reuse_address = True


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=1502)
    parser.add_argument("--silent", action="store_true", help="receive a request but send no response")
    args = parser.parse_args()
    if not 0 <= args.port <= 65535:
        parser.error("port must be between 0 and 65535")
    # Loopback-only for the first WSL exercise.
    server = DeviceServer(("127.0.0.1", args.port), DeviceHandler)
    try:
        server.silent = args.silent
        print("READY 127.0.0.1:{} unit=1 registers=253,604".format(server.server_address[1]), flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            print("Simulator stopped", flush=True)
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
