#!/usr/bin/env python3
"""Every Unity test in test/ is actually run.

A Unity test runs only if its suite's main() names it in RUN_TEST(). A test
function that is written but never registered compiles, links (the
unused-static warning is the only signal, and it scrolls past), and asserts
nothing -- while the reader of the suite believes the behaviour is pinned.
The alarm-clock mutation rounds found one such test
(test_alert_tones_refuse_the_wake_melodies) only because a mutant it should
have killed survived. This suite is the standing check so the next one is
found at once, not by luck.

The rule, per suite directory test/test_*/: every function defined as
`[static] void test_<name>(void)` in that directory's .c files must appear as
`RUN_TEST(test_<name>` in one of them, outside comments (a commented-out
RUN_TEST line does not run anything).

Python and registered with add_test() for the reasons given above the
test_check_* registrations in test/CMakeLists.txt: it inspects the tree, not
firmware, and a check that lives outside the ctest sweep stops being run.
"""

import os
import re
import shutil
import tempfile
import unittest

_HERE = os.path.dirname(os.path.abspath(__file__))
_TEST_ROOT = os.path.normpath(os.path.join(_HERE, ".."))

_DEF = re.compile(r"^\s*(?:static\s+)?void\s+(test_\w+)\s*\(\s*void\s*\)\s*\{?",
                  re.M)
_RUN = re.compile(r"\bRUN_TEST\s*\(\s*(test_\w+)")
_COMMENT_OR_STRING = re.compile(
    r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', re.S)


def _strip(src):
    """Blank out comments and string literals, keeping line structure."""
    def repl(m):
        text = m.group(0)
        if text.startswith('"'):
            return '""'
        return "\n" * text.count("\n")
    return _COMMENT_OR_STRING.sub(repl, src)


def unregistered(test_root):
    """Return sorted (suite_dir, function) pairs defined but never run."""
    missing = []
    for entry in sorted(os.listdir(test_root)):
        suite = os.path.join(test_root, entry)
        if not (entry.startswith("test_") and os.path.isdir(suite)):
            continue
        defined, run = set(), set()
        for name in sorted(os.listdir(suite)):
            if not name.endswith(".c"):
                continue
            with open(os.path.join(suite, name), encoding="utf-8") as f:
                code = _strip(f.read())
            defined.update(_DEF.findall(code))
            run.update(_RUN.findall(code))
        missing.extend((entry, fn) for fn in sorted(defined - run))
    return missing


class _Fixture(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.root)

    def suite(self, name, src):
        d = os.path.join(self.root, name)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, name + ".c"), "w", encoding="utf-8") as f:
            f.write(src)


class TestScanner(_Fixture):
    """The ways this check could pass silently."""

    def test_registered_test_passes(self):
        self.suite("test_a", "static void test_x(void) {}\n"
                             "int main(void) { RUN_TEST(test_x); }\n")
        self.assertEqual(unregistered(self.root), [])

    def test_unregistered_static_test_is_reported(self):
        self.suite("test_a", "static void test_x(void) {}\n"
                             "static void test_y(void)\n{\n}\n"
                             "int main(void) { RUN_TEST(test_x); }\n")
        self.assertEqual(unregistered(self.root), [("test_a", "test_y")])

    def test_unregistered_non_static_test_is_reported(self):
        self.suite("test_a", "void test_y(void) {}\nint main(void) {}\n")
        self.assertEqual(unregistered(self.root), [("test_a", "test_y")])

    def test_commented_out_run_test_does_not_count(self):
        self.suite("test_a", "static void test_y(void) {}\n"
                             "int main(void) {\n"
                             "    // RUN_TEST(test_y);\n"
                             "    /* RUN_TEST(test_y); */\n"
                             "}\n")
        self.assertEqual(unregistered(self.root), [("test_a", "test_y")])

    def test_run_test_in_a_string_does_not_count(self):
        self.suite("test_a", "static void test_y(void) {}\n"
                             'const char *s = "RUN_TEST(test_y)";\n')
        self.assertEqual(unregistered(self.root), [("test_a", "test_y")])

    def test_prefix_name_does_not_cover_the_longer_one(self):
        self.suite("test_a", "static void test_y(void) {}\n"
                             "static void test_y_more(void) {}\n"
                             "int main(void) { RUN_TEST(test_y_more); }\n")
        self.assertEqual(unregistered(self.root), [("test_a", "test_y")])

    def test_registration_in_another_suite_does_not_count(self):
        self.suite("test_a", "static void test_y(void) {}\n")
        self.suite("test_b", "static void test_y(void) {}\n"
                             "int main(void) { RUN_TEST(test_y); }\n")
        self.assertEqual(unregistered(self.root), [("test_a", "test_y")])

    def test_helpers_with_arguments_are_not_tests(self):
        self.suite("test_a", "static void test_helper(int n) {}\n"
                             "static int test_count(void) { return 0; }\n")
        self.assertEqual(unregistered(self.root), [])


class TestTree(unittest.TestCase):
    def test_every_test_in_the_tree_is_run(self):
        missing = unregistered(_TEST_ROOT)
        self.assertEqual(
            missing, [],
            "defined but never passed to RUN_TEST: " +
            ", ".join("%s/%s" % m for m in missing))

    def test_the_tree_scan_sees_the_suites(self):
        # Guards the check itself: a path or pattern slip that found no
        # tests at all would make the test above pass vacuously.
        count = 0
        for entry in os.listdir(_TEST_ROOT):
            suite = os.path.join(_TEST_ROOT, entry)
            if entry.startswith("test_") and os.path.isdir(suite):
                for name in os.listdir(suite):
                    if name.endswith(".c"):
                        with open(os.path.join(suite, name),
                                  encoding="utf-8") as f:
                            count += len(_DEF.findall(_strip(f.read())))
        self.assertGreater(count, 1000)


if __name__ == "__main__":
    unittest.main()
