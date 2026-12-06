import json
import os
from pathlib import Path
import select
import socket
import struct
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[2]
BIN = Path(os.environ.get("QUIZ_BIN_DIR", ROOT / "bin"))
FIXTURE = (ROOT / "tests/fixtures/protocol.ndjson").read_bytes().splitlines()


def frame(payload):
    if not isinstance(payload, bytes):
        payload = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode()
    return struct.pack("!I", len(payload)) + payload


def request(request_id, op="PING", data=None, version=1):
    return {"v": version, "kind": "REQUEST", "id": request_id, "op": op,
            "data": {} if data is None else data}


def read_exact(connection, count):
    chunks = bytearray()
    while len(chunks) < count:
        chunk = connection.recv(count - len(chunks))
        if not chunk:
            raise EOFError("Connection closed in the middle of a frame")
        chunks.extend(chunk)
    return chunks


def receive(connection):
    size, = struct.unpack("!I", read_exact(connection, 4))
    if not 1 <= size <= 262144:
        raise ValueError(f"Invalid frame size: {size}")
    return json.loads(read_exact(connection, size))


class ServerTestCase(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="quiz-integration-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.log = self.root / "server.jsonl"
        self.database = self.root / "quiz.db"
        self.server = None
        self.addCleanup(self.stop_server)
        self.start_server()

    def start_server(self):
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            self.port = reservation.getsockname()[1]
        self.server = subprocess.Popen(
            [BIN / "quiz_server", "--port", str(self.port), "--db", self.database,
             "--log", self.log],
            cwd=self.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        ready, _, _ = select.select([self.server.stdout], [], [], 5)
        self.assertTrue(ready, "Timed out waiting for server startup")
        self.assertEqual(self.server.stdout.readline().strip(), f"Listening on 127.0.0.1:{self.port}")
        self.assertEqual(self.database.stat().st_mode & 0o777, 0o600)

    def stop_server(self):
        server, self.server = self.server, None
        if server is None:
            return
        if server.poll() is None:
            server.terminate()
        try:
            _, errors = server.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            server.kill()
            _, errors = server.communicate(timeout=5)
            self.fail(f"Server failed to stop: {errors}")
        self.assertEqual(server.returncode, 0, errors)
        self.assertNotIn("Sanitizer", errors)
        self.assertNotIn("runtime error:", errors)

    def connect(self, receive_buffer=None):
        connection = socket.socket()
        self.addCleanup(connection.close)
        connection.settimeout(3)
        if receive_buffer is not None:
            connection.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, receive_buffer)
        connection.connect(("127.0.0.1", self.port))
        return connection

    def assert_closed(self, connection):
        try:
            self.assertEqual(connection.recv(1), b"")
        except ConnectionResetError:
            pass

    def assert_ping(self, connection, request_id):
        connection.sendall(frame(request(request_id)))
        response = receive(connection)
        self.assertEqual((response["id"], response["op"], response["ok"]),
                         (request_id, "PING", True))
        self.assertIs(type(response["data"]["server_time_ms"]), int)

    def audit_records(self):
        records = self.log.read_text(encoding="utf-8").splitlines(keepends=True)
        return [json.loads(line) for line in records if line.endswith("\n")]


class TransportTests(ServerTestCase):
    def test_two_clients_are_independent_and_quit_flushes(self):
        first, second = self.connect(), self.connect()
        self.assert_ping(first, 1)
        self.assert_ping(second, 1)
        first.sendall(frame(request(2, "QUIT")) + frame(request(3)))
        self.assertEqual(receive(first)["data"], {"closing": True})
        self.assert_closed(first)
        self.assert_ping(second, 2)
        connects = [row for row in self.audit_records() if row["event"] == "CONNECT"]
        self.assertEqual([row["connection_id"] for row in connects], [1, 2])

    def test_fragmented_header_body_and_utf8(self):
        # NET-01. Split both the length header and a UTF-8 character.
        with self.connect() as client:
            ping, unknown, quit_request, _ = map(frame, FIXTURE)
            for byte in ping:
                client.sendall(bytes([byte]))
            self.assertEqual(receive(client)["op"], "PING")
            offset = unknown.index("Ể".encode()) + 1
            client.sendall(unknown[:offset])
            client.settimeout(0.1)
            with self.assertRaises(TimeoutError):
                client.recv(1)
            client.settimeout(3)
            client.sendall(unknown[offset:] + quit_request)
            response = receive(client)
            self.assertEqual(response["op"], "KIỂM_TRA")
            self.assertEqual(response["error"]["code"], "UNKNOWN_OPERATION")
            self.assertEqual(receive(client)["data"], {"closing": True})
            self.assert_closed(client)

    def test_coalesced_frames_drain_after_dispatch_budget(self):
        # NET-02. Completed frames must drain without a new socket read.
        with self.connect() as client:
            sent = b"".join(frame(request(number)) for number in range(1, 14))
            client.sendall(sent[:-1])
            self.assertEqual([receive(client)["id"] for _ in range(12)], list(range(1, 13)))
            client.settimeout(0.1)
            with self.assertRaises(TimeoutError):
                client.recv(1)
            client.settimeout(3)
            client.sendall(sent[-1:])
            self.assertEqual(receive(client)["id"], 13)

    def test_maximum_frame_and_disconnect_mid_frame(self):
        with self.connect() as largest, self.connect() as incomplete:
            padded = FIXTURE[0].ljust(262144, b" ")
            largest.sendall(frame(padded))
            self.assertEqual(receive(largest)["id"], 1)
            incomplete.sendall(frame(FIXTURE[0])[:-2])
            incomplete.shutdown(socket.SHUT_WR)
            self.assert_closed(incomplete)
            self.assert_ping(largest, 2)

    def test_malformed_frame_closes_only_its_connection(self):
        # NET-03. A stream is never resynchronized after a fatal error.
        cases = [
            struct.pack("!I", 0),
            struct.pack("!I", 262145),
            frame(b'{"v":1,"kind":"REQUEST","id":1,"op":"PING","data":{"x":1,"x":2}}'),
            frame(b'{"v":1,"kind":"REQUEST","id":1,"op":"\xff","data":{}}'),
            frame(b"["),
            frame(b'{"v":1,"kind":"REQUEST","id":1,"op":"PING","data":{}\x00'),
        ]
        with self.connect() as healthy:
            for index, wire in enumerate(cases, start=1):
                with self.subTest(index=index), self.connect() as client:
                    client.sendall(wire + frame(request(2)))
                    self.assert_closed(client)
                    self.assert_ping(healthy, index)

    def test_recoverable_errors_and_version_close(self):
        with self.connect() as client:
            client.sendall(frame(dict(request(1), extra=True)))
            self.assertEqual(receive(client)["error"]["code"], "INVALID_ARGUMENT")
            client.sendall(frame(request(2, data={"typo": True})))
            self.assertEqual(receive(client)["error"]["code"], "INVALID_ARGUMENT")
            self.assert_ping(client, 3)
            client.sendall(frame(dict(request(4, version=2), extra=True)) + frame(request(5)))
            response = receive(client)
            self.assertEqual((response["id"], response["error"]["code"]), (4, "UNSUPPORTED_VERSION"))
            self.assert_closed(client)

    def test_repeated_and_decreasing_ids_close_connection(self):
        for second_id in (2, 1):
            with self.subTest(second_id=second_id), self.connect() as client:
                self.assert_ping(client, 2)
                client.sendall(frame(request(second_id)))
                self.assert_closed(client)

    def test_incomplete_frame_times_out_even_with_a_trickle(self):
        # IO-01. The timeout begins with the first byte, not with the most recent one.
        with self.connect() as incomplete, self.connect() as healthy:
            pending = frame(request(1))
            incomplete.sendall(pending[:1])
            incomplete.settimeout(2)
            with self.assertRaises(TimeoutError):
                incomplete.recv(1)
            incomplete.sendall(pending[1:2])
            self.assert_ping(healthy, 1)
            incomplete.settimeout(9)
            self.assert_closed(incomplete)
            self.assert_ping(healthy, 2)
            self.assertTrue(any(row["event"] == "FRAME_TIMEOUT" for row in self.audit_records()))

    def test_slow_receiver_is_disconnected_without_blocking_other_connections(self):
        # IO-02/03. Pipeline enough large responses to overflow one client's queue.
        op = "X" * (192 * 1024)
        with self.connect(receive_buffer=1024) as slow, self.connect() as healthy:
            slow.settimeout(1)
            for request_id in range(1, 65):
                try:
                    slow.sendall(frame(request(request_id, op)))
                except (BrokenPipeError, ConnectionResetError, TimeoutError):
                    break
                if request_id == 3:
                    self.assert_ping(healthy, 1)
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                if any(row["event"] == "SLOW_CONSUMER" for row in self.audit_records()):
                    break
                time.sleep(0.01)
            else:
                self.fail("Server did not disconnect the slow receiver")
            self.assert_ping(healthy, 2)

    def test_connection_limit_and_slot_reuse(self):
        # LOAD-02. Once all slots are full, accept and immediately close the next socket.
        connections = [self.connect() for _ in range(128)]
        for connection in connections:
            self.assert_ping(connection, 1)
        with self.connect() as excess:
            self.assert_closed(excess)
        connections[0].sendall(frame(request(2, "QUIT")))
        self.assertTrue(receive(connections[0])["data"]["closing"])
        self.assert_closed(connections[0])
        connections[0].close()
        with self.connect() as replacement:
            self.assert_ping(replacement, 1)

    def test_real_client_accepts_multiple_piped_commands_and_eof(self):
        client = subprocess.run(
            [BIN / "quiz_client", "127.0.0.1", str(self.port)],
            input="help\nping\nping", capture_output=True, text=True, timeout=5, check=True,
        )
        lines = client.stdout.splitlines()
        self.assertEqual(lines[0], "Commands: register <username>, login <username>, logout, ping, help, quit")
        responses = [json.loads(line.removeprefix("RESPONSE ")) for line in lines[1:]]
        self.assertEqual([(reply["id"], reply["op"]) for reply in responses],
                         [(1, "PING"), (2, "PING"), (3, "QUIT")])
        self.assertEqual(client.stderr, "")

    def test_cli_dispatches_event_while_stdin_is_waiting(self):
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen()
            listener.settimeout(5)
            port = listener.getsockname()[1]
            with subprocess.Popen(
                [BIN / "quiz_client", "127.0.0.1", str(port)],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            ) as client:
                try:
                    connection, _ = listener.accept()
                    with connection:
                        connection.settimeout(3)
                        connection.sendall(frame(FIXTURE[3]))
                        ready, _, _ = select.select([client.stdout], [], [], 3)
                        self.assertTrue(ready, "CLI waited for input before showing the event")
                        event = json.loads(client.stdout.readline().removeprefix("EVENT "))
                        self.assertEqual(event["data"]["room_id"], 7)
                        client.stdin.write("quit\n")
                        client.stdin.flush()
                        self.assertEqual(receive(connection), request(1, "QUIT"))
                        connection.sendall(frame({
                            "v": 1, "kind": "RESPONSE", "id": 1, "op": "QUIT",
                            "ok": True, "data": {"closing": True},
                        }))
                        _, errors = client.communicate(timeout=3)
                        self.assertEqual(client.returncode, 0, errors)
                finally:
                    if client.poll() is None:
                        client.kill()

    def test_log_cannot_overwrite_database_or_sidecar(self):
        root = self.log.parent
        database = root / "unsafe.db"
        database.write_bytes(b"original database contents")
        sidecar = database.with_suffix(".db-wal")
        sidecar.write_bytes(b"original WAL contents")
        alias = root / "log-alias"
        alias.symlink_to(database)
        for path in (database, sidecar, alias):
            with self.subTest(path=path):
                result = subprocess.run(
                    [BIN / "quiz_server", "--db", database, "--log", path],
                    capture_output=True, text=True, timeout=3,
                )
                self.assertEqual(result.returncode, 1)
                self.assertIn("Audit log must be separate", result.stderr)
        self.assertEqual(database.read_bytes(), b"original database contents")
        self.assertEqual(sidecar.read_bytes(), b"original WAL contents")
