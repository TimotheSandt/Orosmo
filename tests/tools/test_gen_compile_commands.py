import json
import pathlib
import sys
import tempfile
import unittest

TOOLS_DIR = pathlib.Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS_DIR))
import gen_compile_commands as gccdb


class GenCompileCommandsTests(unittest.TestCase):
    def test_project_mode_generates_entries_for_src_and_generated(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "orosmo" / "includes" / "orosmo").mkdir(parents=True)
            (root / "orosmo" / "deps" / "include").mkdir(parents=True)
            (root / "Generated").mkdir(parents=True)
            (root / "src").mkdir(parents=True)
            (root / "src" / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
            (root / "Generated" / "HudView.gen.cpp").write_text("// gen\n", encoding="utf-8")

            out = root / "compile_commands.json"
            rc = gccdb.main([
                "--root", str(root),
                "--mode", "auto",
                "--build-type", "debug",
                "--triplet", "x64-linux",
                "--out", str(out),
            ])
            self.assertEqual(rc, 0)
            data = json.loads(out.read_text(encoding="utf-8"))
            self.assertEqual(len(data), 2)
            files = {pathlib.Path(e["file"]).name for e in data}
            self.assertEqual(files, {"main.cpp", "HudView.gen.cpp"})
            for entry in data:
                args = entry["arguments"]
                self.assertIn("-std=c++23", args)
                self.assertIn("-DDEBUG", args)
                self.assertIn(f"-I{(root / 'orosmo' / 'includes').resolve()}", args)
                # CUI output in the project (contract A76), third-party headers from the package's deps/.
                self.assertIn(f"-I{(root / 'Generated').resolve()}", args)
                self.assertIn(str((root / "orosmo" / "deps" / "include").resolve()), args)

    def test_project_mode_reads_the_addons(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            for folder in ("orosmo/includes/orosmo", "src", "addons/fog/src/deep", "addons/fog/include", "addons/unlisted/src"):
                (root / folder).mkdir(parents=True)
            for source in ("src/main.cpp", "addons/fog/src/fog.cpp", "addons/fog/src/deep/noise.c", "addons/unlisted/src/x.cpp"):
                (root / source).write_text("// x\n", encoding="utf-8")
            (root / "addons" / "addons.mk").write_text(
                "# Written by `orosmo addon`\nADDONS := fog\nADDON_INCLUDE_DIRS := fog/include\nADDON_SOURCE_DIRS := fog/src\n", encoding="utf-8")
            out = root / "compile_commands.json"
            self.assertEqual(gccdb.main(["--root", str(root), "--mode", "project", "--triplet", "x64-linux", "--out", str(out)]), 0)
            entries = {pathlib.Path(e["file"]).name: e["arguments"] for e in json.loads(out.read_text(encoding="utf-8"))}
            self.assertEqual(set(entries), {"main.cpp", "fog.cpp", "noise.c"})
            for name, args in entries.items():
                self.assertIn(f"-I{(root / 'addons' / 'fog' / 'include').resolve()}", args)
                self.assertEqual("-Werror" in args, name == "main.cpp") # warnings of an addon never stop a game
            self.assertEqual(entries["fog.cpp"][-1], str((root / "obj/debug/addons/fog/src/fog.cpp.o").resolve()))

    def test_repo_mode_generates_entries_for_engine_demo_and_tests(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "mk").mkdir(parents=True)
            (root / "mk" / "engine.mk").write_text("# mk\n", encoding="utf-8")
            (root / "include" / "orosmo").mkdir(parents=True)
            (root / "src" / "core").mkdir(parents=True)
            (root / "src" / "core" / "log.cpp").write_text("// log\n", encoding="utf-8")
            (root / "src" / "third_party").mkdir(parents=True)
            (root / "src" / "third_party" / "glad.c").write_text("// c\n", encoding="utf-8")
            (root / "apps" / "demo" / "src").mkdir(parents=True)
            (root / "apps" / "demo" / "src" / "main.cpp").write_text("int main(){}\n", encoding="utf-8")
            (root / "tests" / "core").mkdir(parents=True)
            (root / "tests" / "core" / "log_tests.cpp").write_text("// t\n", encoding="utf-8")

            out = root / "compile_commands.json"
            rc = gccdb.main([
                "--root", str(root),
                "--build-type", "release",
                "--triplet", "x64-linux",
                "--out", str(out),
            ])
            self.assertEqual(rc, 0)
            data = json.loads(out.read_text(encoding="utf-8"))
            self.assertEqual(len(data), 4)

            by_name = {pathlib.Path(e["file"]).name: e for e in data}
            self.assertIn("-std=c++23", by_name["log.cpp"]["arguments"])
            self.assertIn("-DNDEBUG", by_name["log.cpp"]["arguments"])
            self.assertNotIn("-std=c++23", by_name["glad.c"]["arguments"])
            self.assertIn(f"-I{(root / 'tests').resolve()}", by_name["log_tests.cpp"]["arguments"])


if __name__ == "__main__":
    unittest.main()
