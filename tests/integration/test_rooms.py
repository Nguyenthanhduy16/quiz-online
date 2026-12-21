"""Phòng chờ qua TCP (ROOM-01..06, ACL-02/04, LOG-01)."""
import test_practice as practice


class RoomTests(practice.PracticeTestCase):
    BANK_SIZE = 50

    def test_create_and_list_rooms(self):
        # ROOM-01, ROOM-03, ACL-04
        host = self.user("teacher")
        other = self.user("other")
        self.assertEqual(host.command("ROOM_LIST"), "200 OK ROOMS 0")
        for args in ("0 30", "51 30", "10 29", "10 7201", "01 30", "10", "10 30 2"):
            self.assertEqual(host.command("ROOM_CREATE " + args), "400 BAD_REQUEST INVALID_ARGUMENT")
        self.assertEqual(host.command("ROOM_LIST 1"), "400 BAD_REQUEST INVALID_ARGUMENT")
        self.assertEqual(host.command("ROOM_CREATE 1 30"), "200 OK ROOM 1")
        self.assertEqual(other.command("ROOM_CREATE 50 7200"), "200 OK ROOM 2")
        self.assertEqual(self.block(host, "ROOM_LIST"), ("200 OK ROOMS 2", [
            "ROOM 2 other WAITING 50 7200 0", "ROOM 1 teacher WAITING 1 30 0"]))
        self.assertIn("ROOM_CREATED user=1 room=1", "\n".join(self.log_lines()))

    def test_rooms_survive_restart_newest_first(self):
        # ROOM-03, DATA-01: danh sách đọc lại từ rooms.txt, phòng mới nhất trước.
        host = self.user("teacher")
        self.assertEqual(host.command("ROOM_CREATE 5 60"), "200 OK ROOM 1")
        host.close()
        self.stop_server()
        rooms = self.data / "rooms.txt"
        self.assertEqual(rooms.read_text(), "1 1 WAITING 5 60 -\n")
        rooms.write_text("1 1 FINISHED 5 60 -\n")
        self.start_server()
        host = self.connect()
        host.command("LOGIN teacher 12345678")
        self.assertEqual(host.command("ROOM_CREATE 1 30"), "200 OK ROOM 2")
        self.assertEqual(self.block(host, "ROOM_LIST"), ("200 OK ROOMS 2", [
            "ROOM 2 teacher WAITING 1 30 0", "ROOM 1 teacher FINISHED 5 60 0"]))

    def set_room_state(self, state):
        """Đổi trạng thái phòng 1 bằng cách sửa file khi server dừng."""
        self.stop_server()
        rooms = self.data / "rooms.txt"
        fields = rooms.read_text().split()
        fields[2] = state
        rooms.write_text(" ".join(fields) + "\n")
        self.start_server()

    def check_update(self, room_id, count, *clients):
        for client in clients:
            self.assertEqual(client.read_line(), f"EVENT ROOM_UPDATED {room_id} WAITING {count}")

    def test_one_activity_per_user(self):
        # ROOM-06: chủ phòng và thí sinh đều bận, người luyện tập cũng vậy.
        host = self.user("host")
        student = self.user("student")
        other = self.user("other")
        self.assertEqual(host.command("ROOM_CREATE 10 60"), "200 OK ROOM 1")
        self.assertEqual(other.command("ROOM_CREATE 10 60"), "200 OK ROOM 2")
        self.assertEqual(host.command("ROOM_JOIN 1"), "409 CONFLICT ACTIVITY_CONFLICT")
        attempt, _, _, _ = self.start_practice(student)
        for command in ("ROOM_CREATE 1 30", "ROOM_JOIN 1"):
            self.assertEqual(student.command(command), "409 CONFLICT ACTIVITY_CONFLICT")
        self.assertIn("SUBMITTED", student.command(f"SUBMIT {attempt}"))
        self.assertEqual(student.command("ROOM_JOIN 1"), "200 OK JOINED 1 1")
        self.check_update(1, 1, host, student)
        for client in (host, student):
            for command in ("ROOM_CREATE 1 30", "ROOM_JOIN 2", "PRACTICE"):
                self.assertEqual(client.command(command), "409 CONFLICT ACTIVITY_CONFLICT")
        self.assertEqual(student.command("ROOM_LEAVE 1"), "200 OK LEFT 1")
        self.assertEqual(student.command("ROOM_JOIN 2"), "200 OK JOINED 2 1")

    def test_room_permissions_and_states(self):
        # ACL-02/04, ROOM-05, EXAM-01: chỉ kiểm tra điều kiện START ở M3.
        host = self.user("host")
        guest = self.user("guest")
        self.assertEqual(host.command("ROOM_CREATE 50 30"), "200 OK ROOM 1")
        for op in ("ROOM_JOIN", "ROOM_LEAVE", "ROOM_START"):
            self.assertEqual(guest.command(op + " 2"), "404 NOT_FOUND ROOM_NOT_FOUND")
            for args in ("", " 0", " 01", " -1", " 1 2"):
                self.assertEqual(guest.command(op + args), "400 BAD_REQUEST INVALID_ARGUMENT")
        self.assertEqual(guest.command("ROOM_LEAVE 1"), "403 FORBIDDEN NOT_MEMBER")
        self.assertEqual(guest.command("ROOM_START 1"), "403 FORBIDDEN NOT_OWNER")
        self.assertEqual(host.command("ROOM_START 1"), "409 CONFLICT ROOM_EMPTY")
        self.assertEqual(guest.command("ROOM_JOIN 1"), "200 OK JOINED 1 1")
        self.check_update(1, 1, host, guest)
        self.assertEqual(guest.command("ROOM_START 1"), "403 FORBIDDEN NOT_OWNER")
        for state in ("RUNNING", "FINISHED"):
            self.set_room_state(state)
            host = self.connect()
            guest = self.connect()
            host.command("LOGIN host 12345678")
            guest.command("LOGIN guest 12345678")
            for client, command in [(guest, "ROOM_JOIN"), (guest, "ROOM_LEAVE"),
                                    (host, "ROOM_START")]:
                self.assertEqual(client.command(command + " 1"), "409 CONFLICT ROOM_NOT_WAITING")
        self.assertTrue((self.data / "rooms.txt").read_text().endswith(" 2\n"))   # vẫn 1 thành viên
        self.assertEqual(guest.command("ROOM_CREATE 1 30"), "200 OK ROOM 2")

    def test_updates_only_reach_current_members_and_owner(self):
        # ROOM-04: hai thí sinh, một người ngoài, JOIN lặp và LEAVE.
        host = self.user("host")
        alice = self.user("alice")
        bob = self.user("bob")
        outsider = self.user("outsider")
        self.assertEqual(host.command("ROOM_CREATE 10 60"), "200 OK ROOM 1")
        self.assertEqual(alice.command("ROOM_JOIN 1"), "200 OK JOINED 1 1")
        self.check_update(1, 1, host, alice)
        self.assertEqual(alice.command("ROOM_JOIN 1"), "200 OK JOINED 1 1")
        self.assertEqual(bob.command("ROOM_JOIN 1"), "200 OK JOINED 1 2")
        self.check_update(1, 2, host, alice, bob)
        self.assertEqual(alice.command("ROOM_LEAVE 1"), "200 OK LEFT 1")
        self.check_update(1, 1, host, bob)
        self.assertEqual(alice.command("PING"), "200 OK PONG")
        self.assertEqual(outsider.command("PING"), "200 OK PONG")
        self.assertEqual(alice.command("ROOM_JOIN 1"), "200 OK JOINED 1 2")
        self.check_update(1, 2, host, alice, bob)
        self.assertEqual(self.block(host, "ROOM_LIST")[1], ["ROOM 1 host WAITING 10 60 2"])
        logs = "\n".join(self.log_lines())
        self.assertEqual(logs.count("ROOM_JOINED "), 3)
        self.assertIn("ROOM_LEFT user=2 room=1 members=1", logs)

    def test_last_seat_and_restart(self):
        # ROOM-05: hai client cùng giành chỗ cuối. Thoát không mất thành viên.
        host = self.user("host")
        self.assertEqual(host.command("ROOM_CREATE 10 60"), "200 OK ROOM 1")
        for i in range(31):
            member = self.user(f"student{i}")
            self.assertEqual(member.command("ROOM_JOIN 1"), f"200 OK JOINED 1 {i + 1}")
            self.check_update(1, i + 1, host, member)
            member.close()
        first = self.user("first")
        second = self.user("second")
        first.send("ROOM_JOIN 1\n")
        second.send("ROOM_JOIN 1\n")
        replies = [first.read_line(), second.read_line()]
        self.assertCountEqual(replies, ["200 OK JOINED 1 32", "409 CONFLICT ROOM_FULL"])
        winner = (first, second)[replies.index("200 OK JOINED 1 32")]
        self.check_update(1, 32, host, winner)
        self.assertEqual(winner.command("ROOM_JOIN 1"), "200 OK JOINED 1 32")
        self.assertEqual(host.command("PING"), "200 OK PONG")
        self.stop_server()
        self.start_server()
        member = self.connect()
        self.assertIn("LOGGED_IN", member.command("LOGIN student0 12345678"))
        self.assertEqual(self.block(member, "ROOM_LIST")[1], ["ROOM 1 host WAITING 10 60 32"])
        self.assertEqual(member.command("ROOM_LEAVE 1"), "200 OK LEFT 1")
        self.assertEqual(self.block(member, "ROOM_LIST")[1], ["ROOM 1 host WAITING 10 60 31"])


class SmallRoomBankTests(practice.PracticeTestCase):
    BANK_SIZE = 20

    def test_room_needs_enough_questions(self):
        # ROOM-02
        host = self.user("teacher")
        self.assertEqual(host.command("ROOM_CREATE 21 30"), "409 CONFLICT QUESTION_BANK_INSUFFICIENT")
        self.assertEqual(host.command("ROOM_CREATE 20 30"), "200 OK ROOM 1")


class RoomCliTests(practice.CliTestCase):
    def test_student_joins_and_leaves(self):
        host = self.user("host")
        self.assertEqual(host.command("ROOM_CREATE 5 30"), "200 OK ROOM 1")
        self.start_cli()
        self.send_cli("room_join 1")
        self.assertEqual(self.read_cli(), "200 OK JOINED 1 1")
        self.assertEqual(self.read_cli(), "EVENT ROOM_UPDATED 1 WAITING 1")
        self.assertEqual(host.read_line(), "EVENT ROOM_UPDATED 1 WAITING 1")
        self.send_cli("room_leave 1")
        self.assertEqual(self.read_cli(), "200 OK LEFT 1")
        self.assertEqual(host.read_line(), "EVENT ROOM_UPDATED 1 WAITING 0")

    def test_host_receives_update_without_input(self):
        self.start_cli()
        self.send_cli("room_create 10 60")
        self.assertEqual(self.read_cli(), "200 OK ROOM 1")
        student = self.user("student")
        self.assertEqual(student.command("ROOM_JOIN 1"), "200 OK JOINED 1 1")
        self.assertEqual(self.read_cli(), "EVENT ROOM_UPDATED 1 WAITING 1")
