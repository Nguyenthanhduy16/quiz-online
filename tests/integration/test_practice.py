"""Integration test luyện tập qua TCP (PRA-01..03, SUB-01..03, ACL-03, DATA-02, LOG-01)."""
from contextlib import closing
from pathlib import Path
import os
import pty
import select
import sqlite3
import subprocess
import tempfile
import time

import test_transport as transport


def bank_text(count, correct="A"):
    """Ngân hàng count câu, ID 1..count, đáp án đúng đều là correct."""
    lines = [f"{i}|Câu hỏi số {i} về socket?|Lựa chọn {i}A|Lựa chọn {i}B|"
             f"Lựa chọn {i}C|Lựa chọn {i}D|{correct}" for i in range(1, count + 1)]
    return "\n".join(lines) + "\n"


class PracticeTestCase(transport.ServerTestCase):
    BANK_SIZE = 12

    def setUp(self):
        # Như ServerTestCase.setUp, nhưng nạp ngân hàng câu hỏi trước khi server chạy.
        directory = tempfile.TemporaryDirectory(prefix="quiz-practice-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.log = self.root / "server.log"
        self.database = self.root / "quiz.db"
        self.server = None
        self.addCleanup(self.stop_server)
        if self.BANK_SIZE > 0:
            bank = self.root / "bank.txt"
            bank.write_text(bank_text(self.BANK_SIZE), encoding="utf-8")
            subprocess.run([transport.BIN / "quiz_server", "--db", self.database,
                            "--import-questions", bank],
                           cwd=self.root, capture_output=True, check=True, timeout=10)
        self.start_server()

    def user(self, name):
        client = self.connect()
        self.assertEqual(client.command(f"REGISTER {name} 12345678").split()[:3],
                         ["200", "OK", "REGISTERED"])
        self.assertEqual(client.command(f"LOGIN {name} 12345678").split()[:3],
                         ["200", "OK", "LOGGED_IN"])
        return client

    def block(self, client, line):
        """Gửi lệnh có response dạng khối; trả về (dòng đầu, các dòng dữ liệu)."""
        header = client.command(line)
        if not header.startswith("200 OK"):
            return header, []
        count = int(header.split()[-1])
        return header, [client.read_line() for _ in range(count)]

    def start_practice(self, client):
        header, lines = self.block(client, "PRACTICE")
        parts = header.split()
        self.assertEqual(parts[:3], ["200", "OK", "ATTEMPT"], header)
        questions = [int(line.split()[1]) for line in lines]
        return int(parts[3]), header, lines, questions


class PracticeCliTests(PracticeTestCase):
    BANK_SIZE = 10   # luôn có mã câu 1..10, dù thứ tự ngẫu nhiên

    def start_cli(self):
        self.master, slave = pty.openpty()
        self.addCleanup(os.close, self.master)
        try:
            client = subprocess.Popen(
                [transport.BIN / "quiz_client", "127.0.0.1", str(self.port)],
                stdin=slave, stdout=slave, stderr=slave,
            )
        finally:
            os.close(slave)
        self.addCleanup(client.wait, timeout=3)
        self.addCleanup(client.terminate)
        self.prompt()
        self.prompt("register alice 12345678")
        self.assertIn("LOGGED_IN", self.prompt("login alice 12345678"))

    def prompt(self, command=None):
        if command:
            os.write(self.master, (command + "\n").encode())
        data = bytearray()
        limit = time.monotonic() + 5
        while not data.endswith(b"> "):
            ready, _, _ = select.select([self.master], [], [], max(0, limit - time.monotonic()))
            self.assertTrue(ready, data)
            data.extend(os.read(self.master, 4096))
        return data.decode().replace("\r", "")

    def test_display_questions_saved_choices_and_score(self):
        # PRA-01/02, SUB-01: một câu đúng, một câu sai và tám câu bỏ trống.
        self.start_cli()
        quiz = self.prompt("practice")
        self.assertIn("Bài 1 · Đang làm · 10 câu · Còn 05:00", quiz)
        for i in range(1, 11):
            self.assertIn(f"Câu {i}  Câu hỏi số {i} về socket?", quiz)
            for letter in "ABCD":
                self.assertIn(f"  {letter}. Lựa chọn {i}{letter}\n", quiz)
        self.assertNotIn("đã chọn", quiz)
        self.assertIn("Câu 1 · Đã lưu A", self.prompt("answer 1 1 A"))
        self.assertIn("Câu 2 · Đã lưu B", self.prompt("answer 1 2 B"))
        self.prompt("answer 1 3 A")
        self.assertIn("Câu 3 · Đã bỏ chọn", self.prompt("answer 1 3 -"))
        saved = self.prompt("attempt_get 1")
        self.assertIn("Câu 1 [đã chọn A]", saved)
        self.assertIn("Câu 2 [đã chọn B]", saved)
        self.assertNotIn("Câu 3 [đã chọn", saved)
        for command in ("submit 1", "result 1", "attempt_list"):
            self.assertIn("Bài 1 · Đã nộp · Đúng 1/10 câu", self.prompt(command))

    def test_display_expiry_at_prompt(self):
        # PRA-03: nhận event trên terminal ngay cả khi chưa gõ lệnh tiếp.
        self.SERVER = transport.BIN / "quiz_server_short"
        self.stop_server()
        self.start_server()
        self.start_cli()
        self.prompt("practice")
        self.assertIn("Bài 1 · Hết giờ · Đúng 0/10 câu", self.prompt())
        self.assertIn("200 OK PONG", self.prompt("ping"))


class PracticeTests(PracticeTestCase):
    def test_practice_gives_ten_distinct_questions_without_answers(self):
        # PRA-01
        client = self.user("alice")
        attempt, header, lines, questions = self.start_practice(client)
        self.assertEqual(header, f"200 OK ATTEMPT {attempt} ACTIVE 300 10")
        self.assertEqual(len(set(questions)), 10)
        self.assertTrue(set(questions) <= set(range(1, self.BANK_SIZE + 1)))
        for line in lines:
            q, question_id, saved, rest = line.split(" ", 3)
            self.assertEqual((q, saved), ("Q", "-"))
            # Đúng 5 phần: nội dung và 4 lựa chọn, không có đáp án đúng.
            self.assertEqual(rest.split("|"), [
                f"Câu hỏi số {question_id} về socket?",
                *(f"Lựa chọn {question_id}{c}" for c in "ABCD"),
            ])

        # ROOM-06 phần luyện tập: đang có bài ACTIVE thì không tạo bài thứ hai.
        self.assertEqual(client.command("PRACTICE"), "409 CONFLICT ACTIVITY_CONFLICT")
        self.assertEqual(client.command("PRACTICE now"), "400 BAD_REQUEST INVALID_ARGUMENT")

        self.stop_server()
        log = "\n".join(self.log_lines())
        self.assertIn(f"PRACTICE_STARTED conn=1 user=1 attempt={attempt} questions=10", log)
        self.assertIn("result=ACTIVITY_CONFLICT", log)

    def test_answers_are_saved_and_graded(self):
        # PRA-02, SUB-01, SUB-02
        client = self.user("bob")
        attempt, _, _, questions = self.start_practice(client)
        outside = next(i for i in range(1, self.BANK_SIZE + 1) if i not in questions)

        plan = ["A"] * 6 + ["B", "C"] + ["A", None]   # 6 đúng, 2 sai, 1 sẽ xóa, 1 trống
        for question_id, choice in zip(questions, plan):
            if choice is not None:
                self.assertEqual(client.command(f"ANSWER {attempt} {question_id} {choice}"),
                                 f"200 OK SAVED {attempt} {question_id} {choice}")
        # Đổi đáp án rồi đổi lại; xóa câu thứ 9.
        first = questions[0]
        self.assertEqual(client.command(f"ANSWER {attempt} {first} D"),
                         f"200 OK SAVED {attempt} {first} D")
        self.assertEqual(client.command(f"ANSWER {attempt} {first} A"),
                         f"200 OK SAVED {attempt} {first} A")
        self.assertEqual(client.command(f"ANSWER {attempt} {questions[8]} -"),
                         f"200 OK SAVED {attempt} {questions[8]} -")

        for line in [f"ANSWER {attempt} {outside} A", f"ANSWER {attempt} {first} E",
                     f"ANSWER {attempt} {first} a", f"ANSWER {attempt} {first} AB",
                     f"ANSWER 0{attempt} {first} A", f"ANSWER {attempt} {first}",
                     f"ANSWER {attempt} {first} A 1", f"ANSWER {attempt} -1 A",
                     f"ANSWER {attempt} 99999999999 A", "SUBMIT", "SUBMIT x",
                     "ATTEMPT_GET 0", "RESULT 1 2", "ATTEMPT_LIST 1"]:
            with self.subTest(line=line):
                self.assertEqual(client.command(line), "400 BAD_REQUEST INVALID_ARGUMENT")

        # Lỗi không đổi dữ liệu: đề lấy lại thấy đúng bản đã lưu.
        header, lines = self.block(client, f"ATTEMPT_GET {attempt}")
        self.assertRegex(header, rf"^200 OK ATTEMPT {attempt} ACTIVE (299|300) 10$")
        saved = {int(line.split()[1]): line.split()[2] for line in lines}
        expected = {q: (c or "-") for q, c in zip(questions, plan)}
        expected[questions[8]] = "-"
        self.assertEqual(saved, expected)

        self.assertEqual(client.command(f"RESULT {attempt}"), "409 CONFLICT RESULT_NOT_AVAILABLE")
        self.assertEqual(client.command(f"ATTEMPT_LIST"), "200 OK ATTEMPTS 1")
        self.assertEqual(client.read_line(), f"ATTEMPT {attempt} PRACTICE - ACTIVE -")

        self.assertEqual(client.command(f"SUBMIT {attempt}"),
                         f"200 OK FINAL {attempt} SUBMITTED 6/10")
        self.assertEqual(client.command(f"ANSWER {attempt} {first} B"),
                         "409 CONFLICT ATTEMPT_FINALIZED")
        self.assertEqual(client.command(f"SUBMIT {attempt}"),
                         f"200 OK FINAL {attempt} SUBMITTED 6/10")
        self.assertEqual(client.command(f"RESULT {attempt}"),
                         f"200 OK RESULT {attempt} SUBMITTED 6/10")
        header, lines = self.block(client, f"ATTEMPT_GET {attempt}")
        self.assertEqual(header, f"200 OK ATTEMPT {attempt} SUBMITTED 0 10")
        self.assertEqual(len(lines), 10)

        self.stop_server()
        log = "\n".join(self.log_lines())
        self.assertIn(f"ATTEMPT_SUBMITTED conn=1 user=1 attempt={attempt} correct=6 total=10", log)
        self.assertNotIn("ANSWER", log)   # LOG-02: không ghi đáp án

    def test_resubmit_after_reconnect_returns_same_receipt(self):
        # SUB-03
        client = self.user("carol")
        attempt, _, _, questions = self.start_practice(client)
        client.command(f"ANSWER {attempt} {questions[0]} A")
        client.send(f"SUBMIT {attempt}\n")
        client.close()   # ngắt ngay sau SUBMIT, không đọc response

        client = self.connect()
        self.assertEqual(client.command("LOGIN carol 12345678"), "200 OK LOGGED_IN 1 carol")
        self.assertEqual(client.command(f"SUBMIT {attempt}"),
                         f"200 OK FINAL {attempt} SUBMITTED 1/10")
        self.assertEqual(client.command(f"SUBMIT {attempt}"),
                         f"200 OK FINAL {attempt} SUBMITTED 1/10")

        # Bài cũ đã kết thúc nên được luyện tập tiếp.
        second, _, _, _ = self.start_practice(client)
        self.assertEqual(second, attempt + 1)
        self.assertEqual(client.command("ATTEMPT_LIST"), "200 OK ATTEMPTS 2")
        self.assertEqual(client.read_line(), f"ATTEMPT {second} PRACTICE - ACTIVE -")
        self.assertEqual(client.read_line(), f"ATTEMPT {attempt} PRACTICE - SUBMITTED 1/10")

    def test_other_users_cannot_touch_an_attempt(self):
        # ACL-03
        alice = self.user("alice")
        attempt, _, _, questions = self.start_practice(alice)
        bob = self.user("bob")
        for line in [f"ATTEMPT_GET {attempt}", f"ANSWER {attempt} {questions[0]} A",
                     f"SUBMIT {attempt}", f"RESULT {attempt}"]:
            with self.subTest(line=line):
                self.assertEqual(bob.command(line), "403 FORBIDDEN NOT_OWNER")
        for line in ["ATTEMPT_GET 99", "ANSWER 99 1 A", "SUBMIT 99", "RESULT 99"]:
            with self.subTest(line=line):
                self.assertEqual(bob.command(line), "404 NOT_FOUND ATTEMPT_NOT_FOUND")
        self.assertEqual(bob.command("ATTEMPT_LIST"), "200 OK ATTEMPTS 0")

        # Bài của alice không đổi.
        header, lines = self.block(alice, f"ATTEMPT_GET {attempt}")
        self.assertIn(" ACTIVE ", header)
        self.assertTrue(all(line.split()[2] == "-" for line in lines))

        self.stop_server()
        self.assertIn(f"command=SUBMIT attempt={attempt} reason=NOT_OWNER",
                      "\n".join(self.log_lines()))

    def test_restart_aborts_active_practice(self):
        # DATA-02 phần luyện tập: deadline chỉ có trong RAM nên bài đang làm thành ABORTED.
        client = self.user("dave")
        done, _, _, questions = self.start_practice(client)
        client.command(f"ANSWER {done} {questions[0]} A")
        self.assertEqual(client.command(f"SUBMIT {done}"), f"200 OK FINAL {done} SUBMITTED 1/10")
        active, _, _, questions = self.start_practice(client)
        client.command(f"ANSWER {active} {questions[0]} A")
        client.close()
        self.stop_server()
        self.start_server()

        client = self.connect()
        client.command("LOGIN dave 12345678")
        self.assertEqual(client.command("ATTEMPT_LIST"), "200 OK ATTEMPTS 2")
        self.assertEqual(client.read_line(), f"ATTEMPT {active} PRACTICE - ABORTED -")
        self.assertEqual(client.read_line(), f"ATTEMPT {done} PRACTICE - SUBMITTED 1/10")
        for line in [f"SUBMIT {active}", f"ANSWER {active} {questions[0]} B", f"RESULT {active}"]:
            with self.subTest(line=line):
                self.assertEqual(client.command(line), "409 CONFLICT ATTEMPT_ABORTED")
        header, _ = self.block(client, f"ATTEMPT_GET {active}")
        self.assertEqual(header, f"200 OK ATTEMPT {active} ABORTED 0 10")

        third, _, _, _ = self.start_practice(client)
        self.assertEqual(third, active + 1)
        self.stop_server()
        self.assertIn("ATTEMPT_ABORTED mode=PRACTICE count=1 reason=SERVER_RESTART",
                      "\n".join(self.log_lines()))


class PracticeExpiryTests(PracticeTestCase):
    SERVER = transport.BIN / "quiz_server_short"

    def test_idle_and_offline_attempts_expire(self):
        # PRA-03: cả hai bài phải được chấm dù không có lệnh SUBMIT.
        alice = self.user("alice")
        bob = self.user("bob")
        offline, _, _, _ = self.start_practice(bob)
        bob.close()
        started = time.monotonic()
        attempt, header, _, questions = self.start_practice(alice)
        self.assertEqual(header, f"200 OK ATTEMPT {attempt} ACTIVE 2 10")
        for question, choice in zip(questions, "ABA"):
            self.assertEqual(alice.command(f"ANSWER {attempt} {question} {choice}"),
                             f"200 OK SAVED {attempt} {question} {choice}")

        # Chỉ đọc socket. Một lệnh gửi ở đây có thể che lỗi timer khi poll im lặng.
        self.assertEqual(alice.read_line(), f"EVENT RESULT {attempt} EXPIRED 2/10")
        self.assertGreaterEqual(time.monotonic() - started, 1.99)
        self.assertEqual(alice.command(f"ANSWER {attempt} {questions[1]} A"),
                         "409 CONFLICT ATTEMPT_FINALIZED")
        for _ in range(2):
            self.assertEqual(alice.command(f"SUBMIT {attempt}"),
                             f"200 OK FINAL {attempt} EXPIRED 2/10")
        bob = self.connect()
        self.assertEqual(bob.command("LOGIN bob 12345678"), "200 OK LOGGED_IN 2 bob")
        self.assertEqual(bob.command(f"RESULT {offline}"),
                         f"200 OK RESULT {offline} EXPIRED 0/10")
        self.assertEqual(sum("ATTEMPT_EXPIRED" in line for line in self.log_lines()), 2)

    def test_expiry_retries_after_storage_error(self):
        # DATA-04: chặn lần chốt bài, kiểm tra timer còn hiệu lực sau rollback.
        client = self.user("carol")
        with closing(sqlite3.connect(self.database)) as db:
            db.execute("CREATE TRIGGER fail_expiry BEFORE UPDATE OF status ON attempts "
                       "BEGIN SELECT RAISE(ABORT, 'test storage error'); END")
            attempt, _, _, questions = self.start_practice(client)
            limit = time.monotonic() + 5
            while not any("stage=EXPIRE" in line for line in self.log_lines()):
                if time.monotonic() >= limit:
                    self.fail("Server chưa thử chốt bài hết giờ")
                time.sleep(0.05)
            self.assertEqual(client.command(f"ANSWER {attempt} {questions[0]} A"),
                             "409 CONFLICT DEADLINE_EXCEEDED")
            db.execute("DROP TRIGGER fail_expiry")
        self.assertEqual(client.read_line(), f"EVENT RESULT {attempt} EXPIRED 0/10")
        self.assertEqual(client.command(f"RESULT {attempt}"),
                         f"200 OK RESULT {attempt} EXPIRED 0/10")


class SmallBankTests(PracticeTestCase):
    BANK_SIZE = 9

    def test_bank_with_fewer_than_ten_questions_is_rejected(self):
        client = self.user("erin")
        self.assertEqual(client.command("PRACTICE"), "409 CONFLICT QUESTION_BANK_INSUFFICIENT")
        self.assertEqual(client.command("ATTEMPT_LIST"), "200 OK ATTEMPTS 0")


class EmptyBankTests(PracticeTestCase):
    BANK_SIZE = 0

    def test_empty_bank_is_rejected(self):
        client = self.user("frank")
        self.assertEqual(client.command("PRACTICE"), "409 CONFLICT QUESTION_BANK_INSUFFICIENT")
