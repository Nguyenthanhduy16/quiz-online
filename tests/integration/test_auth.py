"""Integration test tài khoản, phiên và quyền (AUTH-01..07, ACL-01, ACL-04, LOG-01..02)."""
from contextlib import closing
import sqlite3
import subprocess
import threading

import test_transport as transport


# Lệnh bài làm đã cài từ M2; lệnh phòng chờ M3/M4.
ATTEMPT_COMMANDS = [
    "PRACTICE", "ANSWER 1 1 A", "SUBMIT 1", "ATTEMPT_LIST", "ATTEMPT_GET 1", "RESULT 1",
]
ROOM_COMMANDS = [
    "ROOM_CREATE 10 300", "ROOM_LIST", "ROOM_JOIN 1", "ROOM_LEAVE 1", "ROOM_START 1",
    "ROOM_RESULTS 1",
]


class AuthTests(transport.ServerTestCase):
    def register(self, client, username, password="12345678"):
        return client.command(f"REGISTER {username} {password}")

    def test_registration_survives_restart_and_stores_only_salted_hashes(self):
        # AUTH-01, LOG-02
        client = self.connect()
        self.assertEqual(self.register(client, "alice", "secret_pass1"), "200 OK REGISTERED 1")
        self.assertEqual(self.register(client, "bob", "secret_pass1"), "200 OK REGISTERED 2")
        client.close()
        self.stop_server()

        with closing(sqlite3.connect(self.database)) as db:
            rows = db.execute("SELECT username, password_iterations, password_salt, password_hash"
                              " FROM users ORDER BY id").fetchall()
        self.assertEqual([row[0] for row in rows], ["alice", "bob"])
        for _, iterations, salt, password_hash in rows:
            self.assertEqual(iterations, 10000)
            self.assertEqual((len(salt), len(password_hash)), (16, 32))
        self.assertNotEqual(rows[0][3], rows[1][3])   # cùng mật khẩu, khác salt
        for path in self.root.iterdir():
            self.assertNotIn(b"secret_pass1", path.read_bytes(), path)

        self.start_server()
        client = self.connect()
        self.assertEqual(client.command("LOGIN alice secret_pass1"), "200 OK LOGGED_IN 1 alice")

    def test_validates_username_password_and_arguments(self):
        # AUTH-02, ACL-04
        client = self.connect()
        bad = [
            "REGISTER ab 12345678", "REGISTER " + "a" * 33 + " 12345678",
            "REGISTER Alice 12345678", "REGISTER al-ice 12345678",
            "REGISTER alice 1234567", "REGISTER alice " + "x" * 65,
            "REGISTER alice", "REGISTER alice 12345678 1",
            "LOGIN alice", "LOGIN alice 12345678 user_id=1",
        ]
        for line in bad:
            with self.subTest(line=line):
                self.assertEqual(client.command(line), "400 BAD_REQUEST INVALID_ARGUMENT")
        self.assertEqual(client.command("REGISTER abc 12345678"), "200 OK REGISTERED 1")
        self.assertEqual(client.command("REGISTER " + "b" * 32 + " " + "x" * 64),
                         "200 OK REGISTERED 2")

    def test_concurrent_registration_has_one_winner(self):
        # AUTH-03
        clients = [self.connect() for _ in range(2)]
        results = []
        barrier = threading.Barrier(len(clients))

        def register(client):
            barrier.wait()
            results.append(self.register(client, "same_name"))

        threads = [threading.Thread(target=register, args=(c,)) for c in clients]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join(5)
        self.assertEqual(sorted(results), ["200 OK REGISTERED 1", "409 CONFLICT USERNAME_TAKEN"])

    def test_invalid_credentials_share_one_error(self):
        # AUTH-04
        client = self.connect()
        self.register(client, "carol")
        self.assertEqual(client.command("LOGIN carol wrongpass"),
                         "401 UNAUTHORIZED INVALID_CREDENTIALS")
        self.assertEqual(client.command("LOGIN nobody 12345678"),
                         "401 UNAUTHORIZED INVALID_CREDENTIALS")
        self.assertEqual(client.command("LOGIN Bad-Name 12345678"),
                         "401 UNAUTHORIZED INVALID_CREDENTIALS")
        self.assertEqual(client.command("ROOM_LIST"), "401 UNAUTHORIZED AUTH_REQUIRED")

    def test_one_session_and_logout_or_disconnect_frees_it(self):
        # AUTH-05, AUTH-06
        first = self.connect()
        second = self.connect()
        self.register(first, "dave")
        self.assertEqual(first.command("LOGIN dave 12345678"), "200 OK LOGGED_IN 1 dave")
        self.assertEqual(second.command("LOGIN dave 12345678"), "409 CONFLICT SESSION_EXISTS")

        self.assertEqual(first.command("LOGOUT"), "200 OK LOGGED_OUT")
        self.assertEqual(second.command("LOGIN dave 12345678"), "200 OK LOGGED_IN 1 dave")

        second.close()   # mất kết nối cũng giải phóng phiên
        third = self.connect()
        for _ in range(50):
            reply = third.command("LOGIN dave 12345678")
            if reply != "409 CONFLICT SESSION_EXISTS":
                break
        self.assertEqual(reply, "200 OK LOGGED_IN 1 dave")

    def test_session_state_errors(self):
        # AUTH-07
        client = self.connect()
        self.assertEqual(client.command("LOGOUT"), "401 UNAUTHORIZED AUTH_REQUIRED")
        self.register(client, "erin")
        self.register(client, "frank")
        self.assertEqual(client.command("LOGIN erin 12345678"), "200 OK LOGGED_IN 1 erin")
        self.assertEqual(client.command("LOGIN frank 12345678"), "409 CONFLICT ALREADY_LOGGED_IN")
        self.assertEqual(client.command("REGISTER gina 12345678"), "409 CONFLICT ALREADY_LOGGED_IN")
        self.assertEqual(client.command("PING"), "200 OK PONG")

    def test_guest_is_denied_every_protected_command(self):
        # ACL-01
        client = self.connect()
        for line in ATTEMPT_COMMANDS + ROOM_COMMANDS:
            with self.subTest(line=line):
                self.assertEqual(client.command(line), "401 UNAUTHORIZED AUTH_REQUIRED")
        self.register(client, "henry")
        client.command("LOGIN henry 12345678")
        for line in ROOM_COMMANDS:
            with self.subTest(line=line):
                self.assertEqual(client.command(line), "400 BAD_REQUEST UNKNOWN_COMMAND")

    def test_log_records_auth_events_without_passwords(self):
        # LOG-01, LOG-02
        client = self.connect()
        self.register(client, "ivan", "very_secret_1")
        client.command("LOGIN ivan wrong_secret_2")
        client.command("LOGIN ivan very_secret_1")
        client.command("LOGOUT")
        client.command("QUIT")
        client.assert_closed(self)
        self.stop_server()

        lines = self.log_lines()
        text = "\n".join(lines)
        self.assertNotIn("very_secret_1", text)
        self.assertNotIn("wrong_secret_2", text)
        events = [line.split()[1:3] for line in lines]
        for expected in (["INFO", "SERVER_STARTED"], ["INFO", "CONNECT"], ["INFO", "REGISTER"],
                         ["WARN", "LOGIN"], ["INFO", "LOGIN"], ["INFO", "LOGOUT"],
                         ["INFO", "DISCONNECT"], ["INFO", "SERVER_STOPPED"]):
            self.assertIn(expected, events)
        for line in lines:
            self.assertTrue(line.split()[0].isdigit(), line)

    def test_cli_auth_commands_with_piped_input(self):
        commands = ("register jack 12345678\nlogin jack 12345678\nroom_list\n"
                    "logout\nroom_list\nquit\n")
        result = subprocess.run(
            [transport.BIN / "quiz_client", "127.0.0.1", str(self.port)],
            input=commands, capture_output=True, text=True, timeout=5, check=True,
        )
        self.assertEqual(result.stdout.splitlines(), [
            "200 OK REGISTERED 1",
            "200 OK LOGGED_IN 1 jack",
            "400 BAD_REQUEST UNKNOWN_COMMAND",
            "200 OK LOGGED_OUT",
            "401 UNAUTHORIZED AUTH_REQUIRED",
            "200 OK BYE",
        ])
