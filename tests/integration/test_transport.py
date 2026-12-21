"""Integration test truyền dòng và I/O server qua TCP (NET-01..04, IO-01..03, LOAD-02)."""
import os
from pathlib import Path
import select
import socket
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[2]
BIN = Path(os.environ.get("QUIZ_BIN_DIR", ROOT / "bin"))
SAMPLE = ROOT / "data" / "questions.sample.txt"


class LineClient:
    """Client TCP tối giản: gửi dòng, đọc từng dòng response."""

    def __init__(self, port, receive_buffer=None):
        self.sock = socket.socket()
        if receive_buffer is not None:
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, receive_buffer)
        self.sock.settimeout(5)
        self.sock.connect(("127.0.0.1", port))
        self.pending = b""

    def send(self, data):
        self.sock.sendall(data.encode() if isinstance(data, str) else data)

    def read_line(self):
        while b"\n" not in self.pending:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise EOFError("Connection closed")
            self.pending += chunk
        line, self.pending = self.pending.split(b"\n", 1)
        return line.decode()

    def command(self, line):
        self.send(line + "\n")
        return self.read_line()

    def assert_closed(self, test):
        try:
            test.assertEqual(self.sock.recv(1), b"")
        except ConnectionResetError:
            pass

    def close(self):
        self.sock.close()


class ServerTestCase(unittest.TestCase):
    SERVER = BIN / "quiz_server"

    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="quiz-integration-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.log = self.root / "server.log"
        self.data = self.root / "data"
        self.questions = SAMPLE
        self.server = None
        self.addCleanup(self.stop_server)
        self.prepare()
        self.start_server()

    def prepare(self):
        """Lớp con ghi file câu hỏi hoặc dữ liệu trước khi server chạy."""

    def start_server(self):
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            self.port = reservation.getsockname()[1]
        self.server = subprocess.Popen(
            [self.SERVER, "--port", str(self.port), "--data", self.data,
             "--questions", self.questions, "--log", self.log],
            cwd=self.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        ready, _, _ = select.select([self.server.stdout], [], [], 5)
        self.assertTrue(ready, "Timed out waiting for server startup")
        self.assertEqual(self.server.stdout.readline().strip(),
                         f"Listening on 127.0.0.1:{self.port}")
        self.assertEqual(self.data.stat().st_mode & 0o777, 0o700)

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
        client = LineClient(self.port, receive_buffer)
        self.addCleanup(client.close)
        return client

    def log_lines(self):
        return self.log.read_text(encoding="utf-8").splitlines()


class TransportTests(ServerTestCase):
    def test_two_clients_are_independent_and_quit_flushes(self):
        first = self.connect()
        second = self.connect()
        self.assertEqual(first.command("PING"), "200 OK PONG")
        self.assertEqual(second.command("PING"), "200 OK PONG")
        self.assertEqual(first.command("QUIT"), "200 OK BYE")
        first.assert_closed(self)
        self.assertEqual(second.command("PING"), "200 OK PONG")

    def test_line_split_byte_by_byte(self):
        # NET-01. Server chỉ xử lý khi đã nhận '\n'.
        client = self.connect()
        message = b"REGISTER alice 12345678\r\n"
        for i in range(len(message) - 1):
            client.send(message[i:i + 1])
            time.sleep(0.002)
        ready, _, _ = select.select([client.sock], [], [], 0.3)
        self.assertFalse(ready, "Server answered before the line was complete")
        client.send(message[-1:])
        self.assertEqual(client.read_line(), "200 OK REGISTERED 1")

    def test_coalesced_lines_run_in_order(self):
        # NET-02. Ba dòng trong một lần gửi; dòng cuối chỉ chạy khi có '\n'.
        client = self.connect()
        client.send("PING\nREGISTER bob 12345678\nLOGIN bob 123")
        self.assertEqual(client.read_line(), "200 OK PONG")
        self.assertEqual(client.read_line(), "200 OK REGISTERED 1")
        ready, _, _ = select.select([client.sock], [], [], 0.3)
        self.assertFalse(ready, "Server ran an incomplete line")
        client.send("45678\n")
        self.assertEqual(client.read_line(), "200 OK LOGGED_IN 1 bob")

    def test_bad_lines(self):
        # NET-03. Lỗi cú pháp giữ kết nối; dòng quá dài thì đóng đúng kết nối đó.
        client = self.connect()
        other = self.connect()
        client.send("\n   \n")   # dòng rỗng bị bỏ qua
        self.assertEqual(client.command("FOO"), "400 BAD_REQUEST UNKNOWN_COMMAND")
        self.assertEqual(client.command("ping"), "200 OK PONG")   # không phân biệt hoa thường
        self.assertEqual(client.command("PING extra"), "400 BAD_REQUEST INVALID_ARGUMENT")
        self.assertEqual(client.command("PING"), "200 OK PONG")

        client.send("A" * 600 + "\n")
        self.assertEqual(client.read_line(), "400 BAD_REQUEST LINE_TOO_LONG")
        client.assert_closed(self)
        self.assertEqual(other.command("PING"), "200 OK PONG")
        self.assertTrue(any("BAD_LINE" in line for line in self.log_lines()))

    def test_partial_sends_keep_every_byte(self):
        # NET-04. Client không đọc làm send() của server trả thiếu/EAGAIN; sau đó đọc hết.
        client = self.connect(receive_buffer=4096)
        count = 5000
        client.send("PING\n" * count)
        time.sleep(0.5)
        for _ in range(count):
            self.assertEqual(client.read_line(), "200 OK PONG")
        self.assertEqual(client.command("QUIT"), "200 OK BYE")

    def test_silent_partial_line_does_not_block_others(self):
        # IO-01
        silent = self.connect()
        silent.send("REGISTER sle")
        other = self.connect()
        self.assertEqual(other.command("REGISTER other 12345678"), "200 OK REGISTERED 1")
        self.assertEqual(other.command("PING"), "200 OK PONG")

    def test_slow_client_is_disconnected_without_blocking_others(self):
        # IO-02. Bộ đệm gửi vượt 256 KiB thì đóng client chậm.
        slow = self.connect(receive_buffer=4096)
        other = self.connect()
        try:
            for _ in range(20):
                slow.send("PING\n" * 5000)
        except (BrokenPipeError, ConnectionResetError):
            pass
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            if any("SLOW_CLIENT" in line for line in self.log_lines()):
                break
            time.sleep(0.05)
        self.assertTrue(any("SLOW_CLIENT" in line for line in self.log_lines()))
        self.assertEqual(other.command("PING"), "200 OK PONG")

    def test_disconnect_mid_line_runs_nothing(self):
        # IO-03
        client = self.connect()
        client.send("REGISTER carol 1234")
        client.close()
        other = self.connect()
        self.assertEqual(other.command("REGISTER carol 12345678"), "200 OK REGISTERED 1")

    def test_connection_limit_and_slot_reuse(self):
        # LOAD-02. Kết nối thứ 129 nhận 503 rồi bị đóng; ô trống được dùng lại.
        clients = [self.connect() for _ in range(128)]
        for client in clients:
            self.assertEqual(client.command("PING"), "200 OK PONG")
        extra = self.connect()
        self.assertEqual(extra.read_line(), "503 BUSY LIMIT_EXCEEDED")
        extra.assert_closed(self)

        clients[0].command("QUIT")
        clients[0].assert_closed(self)
        replacement = self.connect()
        self.assertEqual(replacement.command("PING"), "200 OK PONG")

    def test_cli_sends_piped_commands_and_quits_at_eof(self):
        client = subprocess.run(
            [BIN / "quiz_client", "127.0.0.1", str(self.port)],
            input="help\nping\n  PING  \nping", capture_output=True, text=True,
            timeout=5, check=True,
        )
        lines = client.stdout.splitlines()
        self.assertTrue(lines[0].startswith("Commands"))
        responses = [line for line in lines if line[:3].isdigit()]
        self.assertEqual(responses, ["200 OK PONG"] * 3 + ["200 OK BYE"])
        self.assertEqual(client.stderr, "")

    def test_cli_waits_for_all_questions_before_next_command(self):
        # NET-01, PRA-01: tách header và câu hỏi thành các lần gửi riêng.
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen()
            listener.settimeout(5)
            port = listener.getsockname()[1]
            with subprocess.Popen(
                [BIN / "quiz_client", "127.0.0.1", str(port)],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            ) as client:
                try:
                    client.stdin.write(b"practice\nquit\n")
                    client.stdin.flush()
                    conn, _ = listener.accept()
                    with conn, conn.makefile("rb") as requests:
                        conn.settimeout(3)
                        self.assertEqual(requests.readline(), b"PRACTICE\n")
                        header = b"200 OK ATTEMPT 1 ACTIVE 300 2\n"
                        first = b"Q 8 - First question?|a|b|c|d\n"
                        second = b"Q 3 - Second question?|a|b|c|d\n"
                        conn.sendall(header + first)
                        self.assertFalse(select.select([conn], [], [], 0.2)[0])
                        conn.sendall(second)
                        self.assertEqual(requests.readline(), b"QUIT\n")
                        conn.sendall(b"200 OK BYE\n")
                    output, errors = client.communicate(timeout=3)
                    self.assertEqual(client.returncode, 0, errors)
                    self.assertEqual(output, header + first + second + b"200 OK BYE\n")
                finally:
                    if client.poll() is None:
                        client.kill()

    def test_cli_shows_event_while_waiting_for_keyboard(self):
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
                        connection.sendall(b"EVENT ROOM_FINISHED 7\n")
                        ready, _, _ = select.select([client.stdout], [], [], 3)
                        self.assertTrue(ready, "CLI waited for input before showing the event")
                        self.assertEqual(client.stdout.readline(), "EVENT ROOM_FINISHED 7\n")
                        client.stdin.write("quit\n")
                        client.stdin.flush()
                        self.assertEqual(connection.recv(64), b"QUIT\n")
                        connection.sendall(b"200 OK BYE\n")
                    _, errors = client.communicate(timeout=3)
                    self.assertEqual(client.returncode, 0, errors)
                finally:
                    if client.poll() is None:
                        client.kill()


if __name__ == "__main__":
    unittest.main()
