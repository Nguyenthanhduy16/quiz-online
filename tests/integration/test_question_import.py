"""Integration test nạp ngân hàng câu hỏi bằng --import-questions (QB-01..03)."""
from contextlib import closing
from pathlib import Path
import sqlite3
import subprocess
import tempfile
import unittest

from test_transport import BIN, ROOT


SAMPLE = ROOT / "data" / "questions.sample.txt"


class QuestionImportTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="quiz-import-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.database = self.root / "quiz.db"

    def run_import(self, path):
        return subprocess.run(
            [BIN / "quiz_server", "--db", self.database, "--import-questions", path],
            cwd=self.root, capture_output=True, text=True, timeout=10,
        )

    def write(self, name, text):
        path = self.root / name
        path.write_bytes(text.encode() if isinstance(text, str) else text)
        return path

    def rows(self):
        with closing(sqlite3.connect(self.database)) as db:
            return db.execute("SELECT id, text, option_a, option_b, option_c, option_d,"
                              " correct_choice, active FROM questions ORDER BY id").fetchall()

    def sample_lines(self):
        lines = SAMPLE.read_text(encoding="utf-8").splitlines()
        return [line for line in lines if line.strip() and not line.startswith("#")]

    def test_imports_sample_bank(self):
        # QB-01
        result = self.run_import(SAMPLE)
        self.assertEqual(result.returncode, 0, result.stderr)
        lines = self.sample_lines()
        self.assertGreaterEqual(len(lines), 50)
        self.assertEqual(result.stdout.strip(), f"Imported {len(lines)} questions from {SAMPLE}")

        rows = self.rows()
        self.assertEqual(len(rows), len(lines))
        expected = {int(fields[0]): fields for fields in (line.split("|") for line in lines)}
        for row in rows:
            fields = expected[row[0]]
            self.assertEqual(list(row[1:7]), fields[1:7])   # UTF-8 giữ nguyên
            self.assertEqual(row[7], 1)
        self.assertEqual(self.database.stat().st_mode & 0o777, 0o600)

    def test_rejects_invalid_file_without_partial_import(self):
        # QB-02: dòng tốt trước dòng lỗi cũng không được ghi.
        good = "1|Câu một|a|b|c|d|A\n2|Câu hai|a|b|c|d|B\n"
        cases = {
            "missing field": "3|q|a|b|c|A\n",
            "extra field": "3|q|a|b|c|d|A|x\n",
            "bad id": "x3|q|a|b|c|d|A\n",
            "duplicate id": "1|q|a|b|c|d|A\n",
            "NUL after valid answer": "3|q|a|b|c|d|A\x00extra\n",
            "NUL at start": "\x003|q|a|b|c|d|A\n",
            "bad answer": "3|q|a|b|c|d|E\n",
            "lowercase answer": "3|q|a|b|c|d|a\n",
            "empty field": "3|q||b|c|d|A\n",
            "text too long": "3|" + "x" * 1025 + "|a|b|c|d|A\n",
            "option too long": "3|q|" + "x" * 257 + "|b|c|d|A\n",
            "control char": "3|q\x01|a|b|c|d|A\n",
        }
        for name, bad in cases.items():
            with self.subTest(name):
                result = self.run_import(self.write("bad.txt", "# đầu file\n" + good + bad))
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("line 4:", result.stderr)
                self.assertIn("bad.txt", result.stderr)
                self.assertFalse(self.database.exists() and self.rows())

        result = self.run_import(self.write("bad.txt", good.encode() + b"3|\xc3(|a|b|c|d|A\n"))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("line 3: invalid UTF-8", result.stderr)

        # Đúng biên 1024/256 byte (tính theo byte UTF-8: "ệ" dài 3 byte).
        boundary = "3|" + "ệ" * 341 + "x|" + "o" * 256 + "|b|c|d|C\n"
        result = self.run_import(self.write("ok.txt", good + boundary))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(self.rows()), 3)

    def test_reimport_is_rejected_and_keeps_existing_questions(self):
        # QB-03
        self.assertEqual(self.run_import(self.write("a.txt", "1|Gốc|a|b|c|d|A\n")).returncode, 0)

        result = self.run_import(self.write("b.txt", "2|Mới|a|b|c|d|B\n1|Ghi đè|a|b|c|d|C\n"))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("id 1 already exists", result.stderr)
        self.assertEqual(self.rows(), [(1, "Gốc", "a", "b", "c", "d", "A", 1)])

        self.assertEqual(self.run_import(self.write("c.txt", "2|Mới|a|b|c|d|B\n")).returncode, 0)
        self.assertEqual([row[0] for row in self.rows()], [1, 2])

    def test_reports_missing_or_empty_file(self):
        result = self.run_import(self.root / "missing.txt")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("cannot open file", result.stderr)

        result = self.run_import(self.write("empty.txt", "# trống\n\n"))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no questions in file", result.stderr)

        result = subprocess.run([BIN / "quiz_server", "--import-questions"],
                                cwd=self.root, capture_output=True, text=True, timeout=10)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Usage:", result.stderr)


if __name__ == "__main__":
    unittest.main()
