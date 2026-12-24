"""`make add-dep` d'un projet (apps/demo/Makefile, le Makefile du modèle) : ce qu'il écrit dans vcpkg.json, avec jq puis avec Python.

vcpkg est remplacé par une commande qui ne fait rien. Sans jq (ou sans make), la partie correspondante est passée.
"""

import json
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
NEEDED = ["sh", "make", "python3", "true", "uname", "ls", "sort", "comm", "sed", "tr", "rm", "mv", "mktemp", "grep", "cat", "g++", "gcc", "env",
          "dirname", "basename", "find", "cut", "head", "tail", "awk", "date", "mkdir", "touch", "test", "printf"]


@unittest.skipUnless(os.name == "posix" and shutil.which("make"), "make et un shell POSIX requis")
class AddDep(unittest.TestCase):
    def add(self, dependencies, asked, tools):
        with tempfile.TemporaryDirectory() as directory:
            commands = os.path.join(directory, "commands")
            os.mkdir(commands)
            for tool in tools:
                found = shutil.which(tool)
                if found:
                    os.symlink(found, os.path.join(commands, tool))
            project = os.path.join(directory, "game")
            os.mkdir(project)
            shutil.copy(os.path.join(ROOT, "apps/demo/Makefile"), project)
            with open(os.path.join(project, "config.mk"), "w", encoding="utf-8") as f:
                f.write("PROJECT_NAME ?= game\nEXTRA_LDLIBS ?=\n")
            with open(os.path.join(project, "vcpkg.json"), "w", encoding="utf-8") as f:
                json.dump({"name": "game", "dependencies": dependencies}, f)
            env = {k: v for k, v in os.environ.items() if not k.startswith(("MAKE", "MFLAGS"))}
            env["PATH"] = commands
            done = subprocess.run(["make", "add-dep", "DEP=" + asked, "VCPKG=true", "ENGINE_DIR=" + ROOT], cwd=project, env=env,
                                  capture_output=True, text=True, check=False)
            self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
            with open(os.path.join(project, "vcpkg.json"), encoding="utf-8") as f:
                written = json.load(f)
            self.assertEqual(written["name"], "game")
            return written["dependencies"]

    def check(self, tools):
        docking = {"name": "imgui", "features": ["docking-experimental"]}
        both = {"name": "imgui", "features": ["docking-experimental", "freetype"]}
        cases = [
            ([], "fmt zstd", ["fmt", "zstd"]),
            (["fmt"], "fmt", ["fmt"]),
            (["fmt"], "imgui[docking-experimental,freetype]", ["fmt", both]),
            # Déjà listé (revue de #224) : les fonctions qui manquent s'ajoutent, le reste de l'entrée est gardé.
            (["imgui", "fmt"], "imgui[docking-experimental]", [docking, "fmt"]),
            ([{"name": "imgui"}], "imgui[docking-experimental]", [docking]),
            ([docking], "imgui[freetype,docking-experimental]", [both]),
            ([dict(docking, platform="linux")], "imgui[freetype]", [dict(both, platform="linux")]),
            ([{"name": "imgui", "features": [{"name": "freetype"}]}], "imgui[freetype]", [{"name": "imgui", "features": [{"name": "freetype"}]}]),
            ([both], "imgui", [both]),
        ]
        for before, asked, after in cases:
            with self.subTest(before=before, asked=asked):
                self.assertEqual(self.add(before, asked, tools), after)

    def test_with_python(self):
        self.check(NEEDED)

    @unittest.skipUnless(shutil.which("jq"), "jq absent")
    def test_with_jq(self):
        self.check(NEEDED + ["jq"])


if __name__ == "__main__":
    unittest.main()
