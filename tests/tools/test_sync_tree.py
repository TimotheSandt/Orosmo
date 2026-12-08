"""Tests de tools/sync_tree.py (`make exemple`) ; exécution : python3 -m unittest discover -s tests/tools."""
import importlib.util, io, os, tempfile, unittest
from contextlib import redirect_stdout

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
spec = importlib.util.spec_from_file_location("sync_tree", os.path.join(ROOT, "tools", "sync_tree.py"))
st = importlib.util.module_from_spec(spec); spec.loader.exec_module(st)


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


class SyncTree(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.a = os.path.join(self.tmp.name, "a")
        self.b = os.path.join(self.tmp.name, "b")
        self.dest = os.path.join(self.tmp.name, "dest")

    def tearDown(self):
        self.tmp.cleanup()

    def run_sync(self, *args):
        with redirect_stdout(io.StringIO()):
            return st.main(list(args))

    def test_union_later_source_wins_and_unchanged_files_keep_their_date(self):
        write(os.path.join(self.a, "res/font.ttf"), "police")
        write(os.path.join(self.a, "res/x.txt"), "du moteur")
        write(os.path.join(self.b, "res/x.txt"), "du jeu")
        self.assertEqual(self.run_sync(self.dest, self.a, self.b), 0)
        self.assertEqual(read(os.path.join(self.dest, "res/x.txt")), "du jeu")
        font = os.path.join(self.dest, "res/font.ttf")
        os.utime(font, (1, 1))
        self.assertEqual(st.sync(self.dest, [self.a, self.b], []), (0, 0))  # rien à refaire
        self.assertEqual(os.path.getmtime(font), 1)
        write(os.path.join(self.b, "res/x.txt"), "changé")
        self.assertEqual(st.sync(self.dest, [self.a, self.b], []), (1, 0))
        self.assertEqual(os.path.getmtime(font), 1)

    def test_extra_files_go_except_under_keep(self):
        write(os.path.join(self.a, "src/main.cpp"), "int main() {}")
        write(os.path.join(self.dest, "src/old.cpp"), "ancien")
        write(os.path.join(self.dest, "lib/debug/libx.a"), "archive")
        self.assertEqual(st.sync(self.dest, [self.a], ["lib"]), (1, 1))
        self.assertFalse(os.path.exists(os.path.join(self.dest, "src/old.cpp")))
        self.assertTrue(os.path.exists(os.path.join(self.dest, "lib/debug/libx.a")))

    def test_a_missing_source_is_ignored_and_bad_usage_is_refused(self):
        write(os.path.join(self.a, "f"), "1")
        self.assertEqual(st.sync(self.dest, [self.a, os.path.join(self.tmp.name, "absent")], []), (1, 0))
        with redirect_stdout(io.StringIO()), open(os.devnull, "w") as quiet:
            import contextlib
            with contextlib.redirect_stderr(quiet):
                self.assertEqual(st.main([self.dest]), 2)


if __name__ == "__main__":
    unittest.main()
