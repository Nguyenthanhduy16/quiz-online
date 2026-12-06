import hashlib
from contextlib import closing
import json
import os
import pty
import select
import signal
import sqlite3
import subprocess
import termios
import time

import test_transport as transport
from test_transport import frame, receive, request


def credentials(username, password="  mật khẩu học thử  "):
    return {"username": username, "password": password}


class AuthTests(transport.ServerTestCase):
    def command(self, connection, number, operation, data=None):
        connection.sendall(frame(request(number, operation, data)))
        response = receive(connection)
        self.assertEqual((response["id"], response["op"]), (number, operation))
        return response

    def assert_error(self, response, code):
        self.assertFalse(response["ok"], response)
        self.assertEqual(response["error"]["code"], code)
        self.assertNotIn("data", response)

    def assert_user(self, response, username, active_context=False):
        self.assertTrue(response["ok"], response)
        user = response["data"]["user"]
        self.assertEqual(set(user), {"username", "user_id"})
        self.assertEqual(user["username"], username)
        self.assertIs(type(user["user_id"]), int)
        self.assertGreater(user["user_id"], 0)
        expected = {"user": user, "active_context": None} if active_context else {"user": user}
        self.assertEqual(response["data"], expected)
        return user["user_id"]

    def test_registration_survives_restart_and_persists_only_salted_hashes(self):
        # AUTH-01, LOG-02
        data = credentials("student", "private password\nwith Unicode ắ")
        connection = self.connect()
        user_id = self.assert_user(self.command(connection, 1, "REGISTER", data), "student")
        self.assert_error(self.command(connection, 2, "LOGOUT"), "AUTH_REQUIRED")
        self.assert_user(self.command(connection, 3, "REGISTER", {**data, "username": "peer"}), "peer")

        with closing(sqlite3.connect(self.database)) as database:
            records = database.execute("SELECT username, password_algorithm, password_iterations, "
                                       "password_salt, password_hash FROM users ORDER BY id").fetchall()
        self.assertEqual(len(records), 2)
        for name, algorithm, iterations, salt, stored_hash in records:
            self.assertIn(name, {"student", "peer"})
            self.assertEqual((algorithm, iterations, len(salt), len(stored_hash)),
                             ("pbkdf2_hmac_sha256", 600000, 16, 32))
            self.assertEqual(stored_hash, hashlib.pbkdf2_hmac("sha256", data["password"].encode(),
                                                            salt, iterations))
        self.assertNotEqual(records[0][3], records[1][3])
        self.assertNotEqual(records[0][4], records[1][4])

        self.assert_user(self.command(connection, 4, "LOGIN", data), "student", active_context=True)
        self.stop_server()
        self.start_server()
        response = self.command(self.connect(), 1, "LOGIN", data)
        self.assertEqual(self.assert_user(response, "student", active_context=True), user_id)
        log_text = self.log.read_text(encoding="utf-8")
        self.assertNotIn("private password", log_text)
        self.assertNotIn("password_salt", log_text)
        self.assertNotIn("password_hash", log_text)
        records = self.audit_records()
        register = next(record for record in records if record["event"] == "REGISTER")
        self.assertEqual((register["request_id"], register["user_id"], register["outcome"]),
                         (1, user_id, "SUCCESS"))
        self.assertIs(type(register["duration_ms"]), int)

    def test_validates_username_password_and_payload(self):
        # AUTH-02, ACL-04 (actor supplied by client)
        connection = self.connect()
        invalid = [credentials(name) for name in ("ab", "a" * 33, "Upper", "with space", "việt")]
        invalid += [credentials("student", value) for value in ("7" * 7, "a" + "é" * 64)]
        invalid += [{"username": "student"}, {**credentials("student"), "user_id": 88},
                    credentials("student", 12345678)]
        for number, data in enumerate(invalid, 1):
            with self.subTest(data=data):
                self.assert_error(self.command(connection, number, "REGISTER", data), "INVALID_ARGUMENT")
        number = len(invalid) + 1
        short = credentials("a_0", " 123456 ")
        long = credentials("z" * 32, "é" * 64)
        self.assert_user(self.command(connection, number, "REGISTER", short), short["username"])
        self.assert_user(self.command(connection, number + 1, "REGISTER", long), long["username"])
        self.assert_error(self.command(connection, number + 2, "LOGIN",
                                      {**short, "password": short["password"].strip()}), "INVALID_CREDENTIALS")
        self.assert_user(self.command(connection, number + 3, "LOGIN", short), short["username"], True)

    def test_concurrent_registration_has_one_winner(self):
        # AUTH-03
        first, second = self.connect(), self.connect()
        payload = frame(request(1, "REGISTER", credentials("shared")))
        first.sendall(payload)
        second.sendall(payload)
        responses = sorted([receive(first), receive(second)], key=lambda reply: reply["ok"])
        self.assert_error(responses[0], "USERNAME_TAKEN")
        self.assert_user(responses[1], "shared")
        with closing(sqlite3.connect(self.database)) as database:
            self.assertEqual(database.execute("SELECT count(*) FROM users").fetchone(), (1,))

    def test_invalid_credentials_share_one_error_and_keep_the_connection_guest(self):
        # AUTH-04
        connection = self.connect()
        self.command(connection, 1, "REGISTER", credentials("student"))
        trimmed = credentials("student")["password"].strip()
        first = self.command(connection, 2, "LOGIN", credentials("student", trimmed))
        second = self.command(connection, 3, "LOGIN", credentials("missing", trimmed))
        self.assert_error(first, "INVALID_CREDENTIALS")
        self.assertEqual(first["error"], second["error"])
        self.assert_error(self.command(connection, 4, "LOGOUT"), "AUTH_REQUIRED")
        self.assertTrue(any(record.get("error_code") == "INVALID_CREDENTIALS" and "user_id" not in record
                            for record in self.audit_records() if record["event"] == "LOGIN"))

    def test_one_session_logout_and_disconnect_allow_login_again(self):
        # AUTH-05, AUTH-06
        first, second = self.connect(), self.connect()
        data = credentials("student")
        self.command(first, 1, "REGISTER", data)
        first.sendall(frame(request(2, "LOGIN", data)))
        second.sendall(frame(request(1, "LOGIN", data)))
        first_response, second_response = receive(first), receive(second)
        if first_response["ok"]:
            winner, loser, winner_id, loser_id = first, second, 3, 2
            self.assert_user(first_response, "student", True)
            self.assert_error(second_response, "SESSION_EXISTS")
        else:
            winner, loser, winner_id, loser_id = second, first, 2, 3
            self.assert_error(first_response, "SESSION_EXISTS")
            self.assert_user(second_response, "student", True)
        self.assert_error(self.command(winner, winner_id, "REGISTER", data), "ALREADY_AUTHENTICATED")
        self.assert_error(self.command(winner, winner_id + 1, "LOGOUT", {"user_id": 99}), "INVALID_ARGUMENT")
        self.assertEqual(self.command(winner, winner_id + 2, "LOGOUT")["data"], {"logged_out": True})
        self.assert_user(self.command(loser, loser_id, "LOGIN", data), "student", True)
        loser.close()
        self.assert_user(self.command(self.connect(), 1, "LOGIN", data), "student", True)

    def test_auth_pending_allows_ping_and_quit_without_committing_registration(self):
        # AUTH-07, IO-04
        connection = self.connect()
        data = credentials("cancelled")
        connection.sendall(frame(request(1, "REGISTER", data)) + frame(request(2)) +
                           frame(request(3, "LOGOUT")) + frame(request(4, "QUIT")))
        self.assertEqual(receive(connection)["id"], 2)
        pending = receive(connection)
        self.assertEqual(pending["id"], 3)
        self.assert_error(pending, "AUTH_PENDING")
        self.assertEqual(receive(connection)["data"], {"closing": True})
        self.assert_closed(connection)
        next_connection = self.connect()
        self.assert_user(self.command(next_connection, 1, "REGISTER", data), "cancelled")
        next_connection.sendall(frame(request(2, "LOGIN", data)) + frame(request(3, "QUIT")))
        self.assertEqual(receive(next_connection)["data"], {"closing": True})
        self.assert_closed(next_connection)
        self.assert_user(self.command(self.connect(), 1, "LOGIN", data), "cancelled", True)
        self.assertTrue(any(record.get("error_code") == "CONNECTION_CLOSED" and record["event"] == "REGISTER"
                            for record in self.audit_records()))

    def test_auth_queue_backpressure_keeps_other_client_responsive(self):
        # AUTH-07
        probe = self.connect()
        peers = [self.connect() for _ in range(64)]
        payload = frame(request(1, "LOGIN", credentials("missing")))
        for peer in peers:
            peer.sendall(payload)
        self.assert_ping(probe, 1)
        deadline = time.monotonic() + 3
        busy = False
        while peers and not busy:
            ready, _, _ = select.select(peers, [], [], max(0, deadline - time.monotonic()))
            self.assertTrue(ready, "The server did not reject requests when the auth queue filled")
            for peer in ready:
                response = receive(peer)
                busy |= response.get("error", {}).get("code") == "SERVER_BUSY"
                peers.remove(peer)
        self.assertTrue(busy)
        self.assert_ping(probe, 2)
        self.assertTrue(any(record["event"] == "AUTH_QUEUE_FULL" for record in self.audit_records()))

    def test_guest_middleware_covers_every_protected_operation(self):
        # ACL-01
        protected = ["LOGOUT", "ROOM_CREATE", "ROOM_LIST", "ROOM_GET", "ROOM_JOIN", "ROOM_LEAVE",
                     "ROOM_START", "PRACTICE_START", "ATTEMPT_LIST", "ATTEMPT_GET", "ANSWER_SET",
                     "ATTEMPT_SUBMIT", "RESULT_GET", "ROOM_RESULTS"]
        connection = self.connect()
        for number, operation in enumerate(protected, 1):
            self.assert_error(self.command(connection, number, operation, {"user_id": 1}), "AUTH_REQUIRED")
        with closing(sqlite3.connect(self.database)) as database:
            for table in ("users", "rooms", "attempts"):
                self.assertEqual(database.execute(f"SELECT count(*) FROM {table}").fetchone(), (0,))
        denied = [record for record in self.audit_records() if record["event"] == "PERMISSION_DENIED"]
        self.assertEqual([record["request_id"] for record in denied], list(range(1, len(protected) + 1)))

    def test_locked_database_rejects_registration_without_acking_a_write(self):
        connection = self.connect()
        data = credentials("student")
        with closing(sqlite3.connect(self.database)) as database:
            database.execute("BEGIN IMMEDIATE")
            self.assert_error(self.command(connection, 1, "REGISTER", data), "STORAGE_BUSY")
            self.assertEqual(database.execute("SELECT count(*) FROM users").fetchone(), (0,))
        self.assert_user(self.command(connection, 2, "REGISTER", data), "student")

    def test_cli_auth_commands_support_piped_input(self):
        # AUTH-01, AUTH-06
        result = subprocess.run([transport.BIN / "quiz_client", "127.0.0.1", str(self.port)],
                                input="register student\n  secret phrase  \nlogin student\n  secret phrase  \nlogout\nquit\n",
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("secret phrase", result.stdout + result.stderr)
        responses = [json.loads(line.removeprefix("RESPONSE ")) for line in result.stdout.splitlines()]
        self.assertEqual([(reply["op"], reply["ok"]) for reply in responses],
                         [("REGISTER", True), ("LOGIN", True), ("LOGOUT", True), ("QUIT", True)])

    def test_cli_hides_password_and_restores_echo_on_interrupt(self):
        # AUTH-02
        master, terminal = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, terminal)
        with subprocess.Popen([transport.BIN / "quiz_client", "127.0.0.1", str(self.port)],
                              stdin=terminal, stdout=terminal, stderr=terminal) as client:
            def read_until(token):
                data = bytearray()
                deadline = time.monotonic() + 3
                while token not in data:
                    ready, _, _ = select.select([master], [], [], max(0, deadline - time.monotonic()))
                    self.assertTrue(ready, f"Missing {token!r} in {data!r}")
                    data.extend(os.read(master, 4096))
                return data

            try:
                read_until(b"quiz> ")
                os.write(master, b"register student\n")
                read_until(b"Password: ")
                self.assertFalse(termios.tcgetattr(terminal)[3] & termios.ECHO)
                os.write(master, b"private phrase\n")
                output = read_until(b"quiz> ")
                self.assertIn(b'"op":"REGISTER","ok":true', output)
                self.assertNotIn(b"private phrase", output)
                self.assertTrue(termios.tcgetattr(terminal)[3] & termios.ECHO)

                os.write(master, b"login student\n")
                read_until(b"Password: ")
                self.assertFalse(termios.tcgetattr(terminal)[3] & termios.ECHO)
                client.send_signal(signal.SIGINT)
                self.assertEqual(client.wait(timeout=3), 128 + signal.SIGINT)
                self.assertTrue(termios.tcgetattr(terminal)[3] & termios.ECHO)
            finally:
                if client.poll() is None:
                    client.kill()
