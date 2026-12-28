"""Exercise guest test selection with no disk, network or emulator."""
import argparse
from contextlib import redirect_stderr
from io import StringIO
from pathlib import Path
import subprocess
import sys
import unittest

if __package__:
    from .selection import select_tests
else:
    from selection import select_tests


class Selection(unittest.TestCase):
    def test_lists(self):
        for runner, sample in (("emutest", "gditest16"), ("xptest", "xp_gdi16")):
            with self.subTest(runner=runner):
                path = Path(__file__).with_name(runner + ".py")
                names = subprocess.check_output([sys.executable, "-B", path, "--list"], text=True).splitlines()
                self.assertIn(sample, names)
                self.assertEqual(len(names), len(set(names)))

    def test_subset_in_suite_order(self):
        _, subset = select_tests(argparse.ArgumentParser(), [("a",), ("b",), ("c",)],
                                 ["out"], ["--out", "logs", "--only", "c, a,c"])
        self.assertEqual(subset, [("a",), ("c",)])

    def test_invalid_input(self):
        for argv, message in [(["--only", "a,typo"], "typo"), (["--only", ""], "unknown"), ([], "--out")]:
            with self.subTest(argv=argv), redirect_stderr(StringIO()) as err:
                with self.assertRaises(SystemExit) as result:
                    select_tests(argparse.ArgumentParser(), [("a",)], ["out"], argv)
                self.assertEqual(result.exception.code, 2)
                self.assertIn(message, err.getvalue())
