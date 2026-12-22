"""Thi phòng qua TCP (EXAM-01..03, SUB-05/06, RES-01..03, ACL-02/04, DATA-01/02, LOG-01)."""
import test_practice as practice
import test_transport as transport


class ExamTestCase(practice.PracticeTestCase):
    SERVER = transport.BIN / "quiz_server_short"   # phòng tối thiểu 1 giây thay vì 30
    BANK_SIZE = 10                                 # mọi câu có đáp án đúng là A

    def room_with_members(self, duration, *names):
        """Chủ phòng 'host' tạo phòng 5 câu; các thí sinh JOIN theo thứ tự names."""
        host = self.user("host")
        self.assertEqual(host.command(f"ROOM_CREATE 5 {duration}"), "200 OK ROOM 1")
        members = []
        for count, name in enumerate(names, start=1):
            member = self.user(name)
            self.assertEqual(member.command("ROOM_JOIN 1"), f"200 OK JOINED 1 {count}")
            for client in [host, *members, member]:
                self.assertEqual(client.read_line(), f"EVENT ROOM_UPDATED 1 WAITING {count}")
            members.append(member)
        return host, members

    def read_exam(self, client, room_id, attempt, duration):
        """Đọc EVENT EXAM_STARTED và 5 dòng Q; trả về danh sách mã câu."""
        self.assertEqual(client.read_line(),
                         f"EVENT EXAM_STARTED {room_id} {attempt} ACTIVE {duration} 5")
        lines = [client.read_line() for _ in range(5)]
        for line in lines:
            self.assertTrue(line.startswith("Q "), line)
            self.assertEqual(line.split()[2], "-")             # chưa có đáp án lưu
            self.assertEqual(line.count("|"), 4, line)         # không kèm đáp án đúng
        return [int(line.split()[1]) for line in lines]


class ExamTests(ExamTestCase):
    def test_start_gives_one_exam_to_every_member(self):
        # EXAM-02, EXAM-03, ACL-02: cùng đề cho cả người offline, không tạo bài hai lần.
        host, (alice, bob, carol) = self.room_with_members(60, "alice", "bob", "carol")
        carol.close()
        self.assertEqual(alice.command("ROOM_START 1"), "403 FORBIDDEN NOT_OWNER")
        self.assertEqual(host.command("ROOM_START 1"), "200 OK STARTED 1 60")
        exam = self.read_exam(alice, 1, 1, 60)
        self.assertEqual(self.read_exam(bob, 1, 2, 60), exam)
        self.assertEqual(len(set(exam)), 5)
        self.assertEqual(host.command("PING"), "200 OK PONG")   # START không gửi ROOM_UPDATED

        outsider = self.user("outsider")
        self.assertEqual(host.command("ROOM_START 1"), "409 CONFLICT ROOM_NOT_WAITING")
        self.assertEqual(outsider.command("ROOM_JOIN 1"), "409 CONFLICT ROOM_NOT_WAITING")
        self.assertEqual(alice.command("ROOM_LEAVE 1"), "409 CONFLICT ROOM_NOT_WAITING")
        self.assertEqual(self.block(host, "ROOM_LIST")[1], ["ROOM 1 host RUNNING 5 60 3"])
        rows = (self.data / "attempts.txt").read_text().splitlines()
        self.assertEqual([row.split()[1:4] for row in rows],
                         [["2", "1", "ACTIVE"], ["3", "1", "ACTIVE"], ["4", "1", "ACTIVE"]])

        # Người offline đăng nhập lại và lấy đúng bài, đúng thứ tự câu.
        carol = self.connect()
        self.assertEqual(carol.command("LOGIN carol 12345678"), "200 OK LOGGED_IN 4 carol")
        self.assertEqual(self.block(carol, "ATTEMPT_LIST")[1], ["ATTEMPT 3 ROOM 1 ACTIVE -"])
        header, lines = self.block(carol, "ATTEMPT_GET 3")
        self.assertRegex(header, r"^200 OK ATTEMPT 3 ACTIVE (59|60) 5$")
        self.assertEqual([int(line.split()[1]) for line in lines], exam)

        # Chủ phòng không làm bài, mọi người trong phòng đang bận.
        self.assertEqual(host.command(f"ANSWER 1 {exam[0]} A"), "403 FORBIDDEN NOT_OWNER")
        for client in (host, alice, carol):
            self.assertEqual(client.command("PRACTICE"), "409 CONFLICT ACTIVITY_CONFLICT")
        logs = "\n".join(self.log_lines())
        self.assertIn("ROOM_STARTED user=1 room=1 members=3 questions=5 duration=60", logs)
        # LOG-01: lần bị từ chối ghi rõ ai, lệnh nào, phòng nào.
        self.assertRegex(logs, r"WARN PERMISSION_DENIED conn=\d+ user=2 command=ROOM_START "
                               r"room=1 result=NOT_OWNER")
        self.assertRegex(logs, r"WARN ROOM_START conn=\d+ user=1 command=ROOM_START "
                               r"room=1 result=ROOM_NOT_WAITING")

    def test_scores_are_published_only_when_time_runs_out(self):
        # SUB-05, SUB-06, RES-01..03, ACL-04
        host, (bob, alice, carol) = self.room_with_members(2, "bob", "alice", "carol")
        carol.close()
        self.assertEqual(host.command("ROOM_START 1"), "200 OK STARTED 1 2")
        exam = self.read_exam(bob, 1, 1, 2)
        self.read_exam(alice, 1, 2, 2)

        # alice nộp sớm 2 câu đúng, bob chỉ lưu 1 câu, carol offline không làm gì.
        for question in exam[:2]:
            self.assertEqual(alice.command(f"ANSWER 2 {question} A"), f"200 OK SAVED 2 {question} A")
        self.assertEqual(alice.command("SUBMIT 2"), "200 OK FINAL 2 SUBMITTED PENDING")
        self.assertEqual(alice.command("SUBMIT 2"), "200 OK FINAL 2 SUBMITTED PENDING")
        self.assertEqual(alice.command(f"ANSWER 2 {exam[2]} A"), "409 CONFLICT ATTEMPT_FINALIZED")
        self.assertEqual(alice.command("RESULT 2"), "409 CONFLICT RESULT_NOT_AVAILABLE")
        self.assertEqual(self.block(alice, "ATTEMPT_LIST")[1], ["ATTEMPT 2 ROOM 1 SUBMITTED PENDING"])
        self.assertEqual(bob.command(f"ANSWER 1 {exam[0]} A"), f"200 OK SAVED 1 {exam[0]} A")
        self.assertEqual(host.command("ROOM_RESULTS 1"), "409 CONFLICT ROOM_NOT_FINISHED")

        # Hết giờ: chỉ đọc socket, không gửi lệnh nào.
        self.assertEqual(alice.read_line(), "EVENT RESULT 2 SUBMITTED 2/5")
        self.assertEqual(alice.read_line(), "EVENT ROOM_FINISHED 1")
        self.assertEqual(bob.read_line(), "EVENT RESULT 1 EXPIRED 1/5")
        self.assertEqual(bob.read_line(), "EVENT ROOM_FINISHED 1")
        self.assertEqual(host.read_line(), "EVENT ROOM_FINISHED 1")

        self.assertEqual(self.block(host, "ROOM_RESULTS 1"), ("200 OK RESULTS 1 3", [
            "R alice SUBMITTED 2/5", "R bob EXPIRED 1/5", "R carol EXPIRED 0/5"]))
        self.assertEqual(bob.command("ROOM_RESULTS 1"), "403 FORBIDDEN NOT_OWNER")
        self.assertEqual(alice.command("SUBMIT 2"), "200 OK FINAL 2 SUBMITTED 2/5")
        self.assertEqual(bob.command("RESULT 1"), "200 OK RESULT 1 EXPIRED 1/5")
        self.assertEqual(self.block(host, "ROOM_LIST")[1], ["ROOM 1 host FINISHED 5 2 3"])

        carol = self.connect()
        self.assertEqual(carol.command("LOGIN carol 12345678"), "200 OK LOGGED_IN 4 carol")
        self.assertEqual(carol.command("RESULT 3"), "200 OK RESULT 3 EXPIRED 0/5")
        self.assertEqual(carol.command("RESULT 1"), "403 FORBIDDEN NOT_OWNER")

        # Phòng kết thúc thì mọi người rảnh trở lại.
        self.assertEqual(host.command("ROOM_CREATE 1 30"), "200 OK ROOM 2")
        self.assertTrue(alice.command("PRACTICE").startswith("200 OK ATTEMPT 4 ACTIVE"))
        logs = "\n".join(self.log_lines())
        self.assertEqual(logs.count("ATTEMPT_EXPIRED"), 2)
        self.assertIn("ROOM_FINISHED room=1", logs)

    def test_member_reconnects_during_exam(self):
        # P5-01, AUTH-06, RES-03: mất kết nối vẫn tính giờ; đăng nhập lại lấy bài với
        # đáp án đã lưu, offline lúc hết giờ thì xem điểm sau khi đăng nhập.
        host, (alice, bob) = self.room_with_members(3, "alice", "bob")
        self.assertEqual(host.command("ROOM_START 1"), "200 OK STARTED 1 3")
        exam = self.read_exam(alice, 1, 1, 3)
        self.read_exam(bob, 1, 2, 3)
        self.assertEqual(alice.command(f"ANSWER 1 {exam[0]} A"), f"200 OK SAVED 1 {exam[0]} A")
        alice.close()

        alice = self.connect()
        self.assertEqual(alice.command("ATTEMPT_GET 1"), "401 UNAUTHORIZED AUTH_REQUIRED")
        self.assertEqual(alice.command("LOGIN alice 12345678"), "200 OK LOGGED_IN 2 alice")
        header, lines = self.block(alice, "ATTEMPT_GET 1")
        self.assertRegex(header, r"^200 OK ATTEMPT 1 ACTIVE [0-3] 5$")
        self.assertEqual([line.split()[:3] for line in lines][0], ["Q", str(exam[0]), "A"])
        self.assertEqual([int(line.split()[1]) for line in lines], exam)
        self.assertEqual(alice.command(f"ANSWER 1 {exam[1]} A"), f"200 OK SAVED 1 {exam[1]} A")
        alice.close()   # offline lúc hết giờ: không nhận event, không mất điểm

        self.assertEqual(bob.read_line(), "EVENT RESULT 2 EXPIRED 0/5")
        self.assertEqual(bob.read_line(), "EVENT ROOM_FINISHED 1")
        self.assertEqual(host.read_line(), "EVENT ROOM_FINISHED 1")
        alice = self.connect()
        self.assertEqual(alice.command("LOGIN alice 12345678"), "200 OK LOGGED_IN 2 alice")
        self.assertEqual(self.block(alice, "ATTEMPT_LIST")[1], ["ATTEMPT 1 ROOM 1 EXPIRED 2/5"])
        self.assertEqual(alice.command("RESULT 1"), "200 OK RESULT 1 EXPIRED 2/5")
        disconnects = [line for line in self.log_lines() if " DISCONNECT " in line]
        self.assertEqual(sum(" user=2 " in line for line in disconnects), 2)

    def test_restart_keeps_finished_rooms_waiting_rooms_and_practice(self):
        # DATA-01, DATA-02: chỉ hoạt động đang dở bị hủy; điểm đã công bố, phòng chờ
        # và thành viên còn nguyên. Phiên không được khôi phục.
        host, (alice,) = self.room_with_members(1, "alice")
        self.assertEqual(host.command("ROOM_START 1"), "200 OK STARTED 1 1")
        exam = self.read_exam(alice, 1, 1, 1)
        alice.command(f"ANSWER 1 {exam[0]} A")
        self.assertEqual(alice.command("SUBMIT 1"), "200 OK FINAL 1 SUBMITTED PENDING")
        self.assertEqual(alice.read_line(), "EVENT RESULT 1 SUBMITTED 1/5")
        self.assertEqual(alice.read_line(), "EVENT ROOM_FINISHED 1")
        self.assertEqual(host.read_line(), "EVENT ROOM_FINISHED 1")
        practice, _, _, _ = self.start_practice(alice)
        self.assertEqual(alice.command(f"SUBMIT {practice}"),
                         f"200 OK FINAL {practice} SUBMITTED 0/10")

        bob = self.user("bob")
        self.assertEqual(bob.command("ROOM_CREATE 1 30"), "200 OK ROOM 2")
        carol = self.user("carol")
        self.assertEqual(carol.command("ROOM_JOIN 2"), "200 OK JOINED 2 1")
        self.stop_server()
        self.start_server()

        host = self.connect()
        self.assertEqual(host.command("ROOM_LIST"), "401 UNAUTHORIZED AUTH_REQUIRED")
        host.command("LOGIN host 12345678")
        self.assertEqual(self.block(host, "ROOM_LIST")[1],
                         ["ROOM 2 bob WAITING 1 30 1", "ROOM 1 host FINISHED 5 1 1"])
        self.assertEqual(self.block(host, "ROOM_RESULTS 1"),
                         ("200 OK RESULTS 1 1", ["R alice SUBMITTED 1/5"]))
        alice = self.connect()
        alice.command("LOGIN alice 12345678")
        self.assertEqual(alice.command("RESULT 1"), "200 OK RESULT 1 SUBMITTED 1/5")
        self.assertEqual(alice.command(f"RESULT {practice}"),
                         f"200 OK RESULT {practice} SUBMITTED 0/10")
        carol = self.connect()
        carol.command("LOGIN carol 12345678")
        self.assertEqual(carol.command("ROOM_JOIN 2"), "200 OK JOINED 2 1")   # vẫn là thành viên
        self.assertEqual(carol.command("PRACTICE"), "409 CONFLICT ACTIVITY_CONFLICT")
        self.assertNotIn("ATTEMPT_ABORTED", "\n".join(self.log_lines()))

    def test_restart_aborts_a_running_room(self):
        # DATA-02, A-11: kể cả bài đã nộp sớm cũng bị hủy, không công bố điểm.
        host, (alice, bob) = self.room_with_members(60, "alice", "bob")
        self.assertEqual(host.command("ROOM_START 1"), "200 OK STARTED 1 60")
        self.read_exam(alice, 1, 1, 60)
        self.read_exam(bob, 1, 2, 60)
        self.assertEqual(alice.command("SUBMIT 1"), "200 OK FINAL 1 SUBMITTED PENDING")
        self.stop_server()
        self.start_server()

        host = self.connect()
        alice = self.connect()
        host.command("LOGIN host 12345678")
        alice.command("LOGIN alice 12345678")
        self.assertEqual(alice.command("RESULT 1"), "409 CONFLICT ATTEMPT_ABORTED")
        self.assertEqual(alice.command("SUBMIT 1"), "409 CONFLICT ATTEMPT_ABORTED")
        self.assertEqual(self.block(host, "ROOM_LIST")[1], ["ROOM 1 host FINISHED 5 60 2"])
        self.assertEqual(self.block(host, "ROOM_RESULTS 1"), ("200 OK RESULTS 1 2", [
            "R alice ABORTED -", "R bob ABORTED -"]))
        self.assertIn("ATTEMPT_ABORTED count=2 reason=SERVER_RESTART", "\n".join(self.log_lines()))


class ExamCliTests(practice.CliTestCase):
    SERVER = transport.BIN / "quiz_server_short"

    def test_student_receives_exam_while_waiting_for_keyboard(self):
        host = self.user("host")
        self.assertEqual(host.command("ROOM_CREATE 5 60"), "200 OK ROOM 1")
        self.start_cli()
        self.send_cli("room_join 1")
        self.assertEqual(self.read_cli(), "200 OK JOINED 1 1")
        self.assertEqual(self.read_cli(), "EVENT ROOM_UPDATED 1 WAITING 1")
        self.assertEqual(host.read_line(), "EVENT ROOM_UPDATED 1 WAITING 1")
        self.assertEqual(host.command("ROOM_START 1"), "200 OK STARTED 1 60")
        self.assertEqual(self.read_cli(), "EVENT EXAM_STARTED 1 1 ACTIVE 60 5")
        for _ in range(5):
            self.assertTrue(self.read_cli().startswith("Q "))
