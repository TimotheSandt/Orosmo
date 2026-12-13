"""Tests de tools/check_test_parts.py (lecture de --list-test-cases, couverture des parties de la CI)."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import check_test_parts  # noqa: E402

LISTING = """[doctest] doctest version is "2.4.11"
[doctest] run with "--help" for options
===============================================================================
[doctest] listing all test case names
===============================================================================
a case
another case
a case
===============================================================================
[doctest] unskipped test cases passing the current filters: 3
"""


class ParseListingTests(unittest.TestCase):
    def test_names_between_the_separators(self):
        self.assertEqual(check_test_parts.parse_listing(LISTING), ["a case", "another case", "a case"])

    def test_empty_listing(self):
        self.assertEqual(check_test_parts.parse_listing("[doctest] listing all test case names\n=====\n=====\n"), [])


class CheckTests(unittest.TestCase):
    def test_exact_cover_is_accepted(self):
        self.assertEqual(check_test_parts.check(["a", "b", "a"], {"p1": ["a"], "p2": ["b", "a"]}), [])

    def test_a_case_in_no_part_is_reported(self):
        errors = check_test_parts.check(["a", "b"], {"p1": ["a"]})
        self.assertEqual(errors, ["not run by any part: b"])

    def test_a_case_in_two_parts_is_reported(self):
        errors = check_test_parts.check(["a"], {"p1": ["a"], "p2": ["a"]})
        self.assertEqual(errors, ["run by more than one part (p1, p2): a"])


if __name__ == "__main__":
    unittest.main()
