"""`make run`, `run-debug` et `run-release` donnent ARGS au programme (apps/demo/Makefile, aussi le modèle d'`orosmo init`).

Commande : python3 -m unittest discover -s tests/tools
"""

import pathlib
import re
import unittest

MAKEFILE = pathlib.Path(__file__).resolve().parents[2] / "apps" / "demo" / "Makefile"


def recipe(target: str) -> str:
    """Recette de `target` : les lignes en tabulation qui suivent sa règle."""
    text = MAKEFILE.read_text(encoding="utf-8")
    found = re.search(rf"^{re.escape(target)}(?: [\w-]+)*:[^\n=]*\n((?:\t[^\n]*\n)+)", text, re.MULTILINE)
    assert found, f"{target}: rule not found in {MAKEFILE}"
    return found.group(1)


class DemoRunArgs(unittest.TestCase):
    def test_every_launch_gets_args(self):
        for target, launches in (("run", 2), ("run-debug", 1), ("run-release", 1)):
            with self.subTest(target=target):
                lines = [l for l in recipe(target).splitlines() if re.match(r'\t@?\s*"?\./\$', l)]
                self.assertEqual(len(lines), launches)
                for line in lines:
                    self.assertIn("$(ARGS)", line)


if __name__ == "__main__":
    unittest.main()
