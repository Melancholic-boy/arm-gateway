#!/usr/bin/env python3
"""Exercise v1 TCP and v2 RTU on a real socket and a PTY, without hardware."""

import json
import os
import select
import socket
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import time
from contextlib import ExitStack


def adu(data):
    crc = 0xffff
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xa001 if crc & 1 else 0)
    return data + struct.pack('<H', crc)


class Tcp(socketserver.StreamRequestHandler):
    def handle(self):
        request = self.rfile.read(12)
        assert request[7:] == bytes.fromhex('03 00 00 00 02')
        self.wfile.write(request[:4] + bytes.fromhex('00 07 01 03 04 00 fd 02 5c'))


def check(service, once, directory, tcp_port, master, slave):
    config_path = os.path.join(directory, 'gateway.json')
    database = os.path.join(directory, 'samples.db')
    tcp = dict(id='tcp', address='127.0.0.1', port=tcp_port, interval_ms=170, worker_group='tcp')
    config = dict(schema_version=1, run_seconds=1, storage=dict(path=database),
                  worker_groups=[dict(name='tcp')], devices=[tcp])

    def save():
        with open(config_path, 'w') as file:
            json.dump(config, file)

    def rows():
        data = sql(database, 'SELECT device_id, raw_temperature, raw_humidity, temperature_c '
                             'FROM samples ORDER BY record_id')
        return [(name, int(raw_temp), int(raw_rh), float(temp)) for name, raw_temp, raw_rh, temp in data]

    save()
    subprocess.check_call([service, config_path, '--check'], stdout=subprocess.DEVNULL)
    assert not os.path.exists(database)
    subprocess.check_call([service, config_path], stdout=subprocess.DEVNULL)
    baseline = rows()
    assert baseline and set(baseline) == {('tcp', 253, 604, 25.3)}, baseline

    tcp['transport'] = 'tcp'
    config['worker_groups'].append(dict(name='bus'))
    config.update(schema_version=2, run_seconds=2,
                  serial_buses=[dict(id='bus', path=os.ttyname(slave), worker_group='bus')])
    for station, function in ((1, 3), (2, 4)):
        config['devices'].append(dict(id='rtu' + str(station), transport='rtu', bus='bus', unit_id=station,
                                      interval_ms=230, response_timeout_ms=180, retry_ms=80,
                                      registers=dict(function=function, start_address=station, count=2,
                                                     temperature=dict(offset=0, type='i16', scale=0.1),
                                                     humidity=dict(offset=1, type='u16', scale=0.1))))
    save()
    expected = {1: bytes.fromhex('01 03 00 01 00 02 95 cb'), 2: adu(bytes.fromhex('02 04 00 02 00 02'))}
    replies = {1: adu(bytes.fromhex('01 03 04 ff 85 02 5c')), 2: adu(bytes.fromhex('02 04 04 00 fa 01 f4'))}
    assert expected[1] == adu(expected[1][:-2])

    def serve(process, modes):
        requests = {1: 0, 2: 0}
        buffer = b''
        until = time.monotonic() + 8
        while process.poll() is None:
            assert time.monotonic() < until, 'gateway did not stop'
            if not select.select([master], [], [], 0.05)[0]:
                continue
            buffer += os.read(master, 256)
            if len(buffer) < 8:
                continue
            frame, buffer = buffer[:8], buffer[8:]
            assert frame == expected[frame[0]] and not buffer, frame
            station = frame[0]
            requests[station] += 1
            if station == 1 and requests[1] <= len(modes):
                if modes[requests[1] - 1] == 'silent':
                    assert not select.select([master], [], [], 0.1)[0], 'RTU requests overlapped'
                    continue
                reply = replies[1]
                os.write(master, reply[:-1] + bytes([reply[-1] ^ 1]))
            else:
                os.write(master, replies[station])
        return requests

    with subprocess.Popen([once, config_path, 'rtu1'], stdout=subprocess.PIPE) as process:
        assert serve(process, ())[1] == 1
        assert process.returncode == 0 and b'temperature_c=-12.3' in process.stdout.read()

    with tempfile.TemporaryFile() as log:
        with subprocess.Popen([service, config_path], stdout=log, stderr=log) as process:
            try:
                requested = serve(process, ('silent', 'bad_crc'))
                assert process.returncode == 0 and requested[1] >= 3 and requested[2] > 0
            finally:
                if process.poll() is None:
                    process.kill()
        log.seek(0)
        events = [json.loads(line.decode()) for line in log]
    errors = [e['message'].lower() for e in events if e['event'] == 'collection_failed']
    assert any('timed out' in e for e in errors) and any('crc' in e for e in errors), errors
    current = rows()
    assert current[:len(baseline)] == baseline
    assert set(current[len(baseline):]) == {('tcp', 253, 604, 25.3), ('rtu1', 65413, 604, -12.3), ('rtu2', 250, 500, 25.0)}
    print('PASS v1 DB reuse, TCP + FC03/FC04 RTU, signed value, silent/CRC failure and recovery')
    return database


def sql(database, statement):
    return [line.split('|') for line in subprocess.check_output(['sqlite3', database, statement]).decode().splitlines()]


def upload(database, directory, paths):
    broker, receiver, uploader = paths
    with socket.socket() as reservation:
        reservation.bind(('127.0.0.1', 0))
        port = str(reservation.getsockname()[1])
    config = os.path.join(directory, 'broker.conf')
    sink = os.path.join(directory, 'received.db')
    with open(config, 'w') as file:
        file.write('listener {} 127.0.0.1\nallow_anonymous true\n'.format(port))
        if os.geteuid() == 0:
            file.write('user root\n')
    with ExitStack() as stack, tempfile.TemporaryFile() as log:
        def start(args, output=subprocess.DEVNULL):
            child = stack.enter_context(subprocess.Popen(args, stdout=output, stderr=output))
            stack.callback(child.terminate)
            return child

        broker_process = start([broker, '-c', config])
        receiver_process = start([receiver, sink, port, '0', '1'], log)
        sender_process = start([uploader, database, port, '0', '100'])
        deadline = time.monotonic() + 18
        while sql(database, 'SELECT count(*) FROM outbox') != [['0']]:
            assert all(p.poll() is None for p in (broker_process, receiver_process, sender_process))
            assert time.monotonic() < deadline, 'MQTT outbox did not drain'
            time.sleep(0.1)
        log.seek(0)
        events = log.read().splitlines()
        assert any(line.startswith(b'ack_dropped ') for line in events)
        assert any(line.startswith(b'duplicate ') for line in events)
    identity = sql(database, "SELECT value FROM metadata WHERE key='gateway_id'")[0][0]
    fields = 'record_id device_id collected_at_ms raw_temperature raw_humidity temperature_c humidity_percent'.split()
    source = sql(database, 'SELECT ' + ','.join(fields) + ' FROM samples ORDER BY record_id')
    received = sql(sink, 'SELECT payload FROM received ORDER BY record_id')
    assert len(received) == len(source)
    for (payload,), expected in zip(received, source):
        record = json.loads(payload)
        assert record['gateway_id'] == identity and record['record_id'] == expected[0]
        assert record['device_id'] == expected[1]
        assert all(abs(record[name] - float(value)) < 1e-9 for name, value in zip(fields[2:], expected[2:]))
    print('PASS MQTT lost ACK retry, deduplication and full TCP/RTU reconciliation ({} samples)'.format(len(source)))


if __name__ == '__main__':
    server = socketserver.TCPServer(('127.0.0.1', 0), Tcp)
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    master, slave = os.openpty()
    try:
        with tempfile.TemporaryDirectory(prefix='gateway-v2-') as directory:
            database = check(sys.argv[1], sys.argv[2], directory, server.server_address[1], master, slave)
            if len(sys.argv) == 6:
                upload(database, directory, sys.argv[3:])
    finally:
        os.close(master)
        os.close(slave)
        server.shutdown()
        server.server_close()
