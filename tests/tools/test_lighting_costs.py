"""Tests de tools/lighting_costs.py (exécution : python3 -m unittest discover -s tests/tools)."""
import contextlib, importlib.util, io, os, shutil, subprocess, tempfile, unittest
from pathlib import Path

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
spec = importlib.util.spec_from_file_location("lighting_costs", os.path.join(ROOT, "tools", "lighting_costs.py"))
lc = importlib.util.module_from_spec(spec); spec.loader.exec_module(lc)

LOG = """[INFO] Lighting scene on Vulkan
Perf: pass shadow.atlas gpuMedianMs=0.5000 gpuLowMs=0.4000
Perf: pass scene gpuMedianMs=2.0000 gpuLowMs=1.5000
Perf: pass post.ssr.trace gpuMedianMs=0.7500 gpuLowMs=0.6000
Perf: passes total gpuMedianMs=3.2500 gpuLowMs=2.5000
"""
OLD_LOG = "Perf: pass scene gpuMedianMs=2.0000\nPerf: passes total gpuMedianMs=2.0000\n"
GPU_LOG = "Perf: pass timers source=gpu\n" + LOG
# Repli sans horodatages : la démo écrit des temps CPU, sous des clés `cpu…` (apps/demo/src/Scene/lighting_scene.cpp).
CPU_LOG = """Perf: GPU timers unavailable (no timestamp queries): CPU times of the passes
Perf: pass timers source=cpu
Perf: pass scene cpuMedianMs=2.0000 cpuLowMs=1.5000
Perf: passes total cpuMedianMs=2.0000 cpuLowMs=1.5000
"""


class LightingCosts(unittest.TestCase):
    def test_passes_and_total_are_read_in_order(self):
        passes, total = lc.parse_passes(LOG)
        self.assertEqual(list(passes), ["shadow.atlas", "scene", "post.ssr.trace"])
        self.assertEqual(passes["post.ssr.trace"], 0.75)
        self.assertEqual(total, 3.25)

    def test_tenth_percentile_is_read_and_falls_back_to_the_median(self):
        passes, total = lc.parse_passes(LOG, "low")
        self.assertEqual(passes["scene"], 1.5)
        self.assertEqual(total, 2.5)
        passes, total = lc.parse_passes(OLD_LOG, "low")
        self.assertEqual(passes, {"scene": 2.0})
        self.assertEqual(total, 2.0)

    def test_median_of_runs_pass_by_pass(self):
        runs = [({"scene": 1.0, "a": 4.0}, 5.0), ({"scene": 3.0}, 3.0), ({"scene": 2.0, "a": 2.0}, 4.0)]
        passes, total = lc.median_runs(runs)
        self.assertEqual(passes, {"scene": 2.0, "a": 3.0})
        self.assertEqual(total, 4.0)

    def test_effect_cost_is_the_total_with_it_minus_without_it(self):
        results = {
            "all": ({"scene": 2.0, "post.ssr.trace": 0.75}, 2.75),
            "ssr": ({"scene": 1.8}, 1.8),
            "baked-lighting": ({"scene": 2.1, "post.ssr.trace": 0.75}, 2.85),
        }
        rows = {name: rest for name, *rest in lc.effect_rows(results)}
        delta, scene, added, removed = rows["ssr"]
        self.assertAlmostEqual(delta, 0.95)
        self.assertAlmostEqual(scene, 0.2)
        self.assertEqual(added, ["post.ssr.trace"])
        delta, scene, added, removed = rows["baked-lighting"]
        self.assertAlmostEqual(delta, 0.1)
        self.assertIn("ssr", lc.markdown("vulkan", results))

    def test_cpu_times_are_refused_and_never_read_as_gpu_times(self):
        self.assertEqual(lc.timer_source(GPU_LOG), "gpu")
        self.assertEqual(lc.timer_source(LOG), "gpu")  # sortie sans ligne de source : clés GPU seulement
        self.assertEqual(lc.timer_source(CPU_LOG), "cpu")
        self.assertEqual(lc.timer_source(CPU_LOG.replace("Perf: pass timers source=cpu\n", "")), "cpu")
        self.assertIsNone(lc.timer_source("[INFO] nothing\n"))
        lc.require_gpu_times(GPU_LOG, "run")
        with self.assertRaisesRegex(RuntimeError, "CPU"):
            lc.require_gpu_times(CPU_LOG, "run")
        with self.assertRaisesRegex(RuntimeError, "aucun temps"):
            lc.require_gpu_times("[INFO] nothing\n", "run")
        with self.assertRaises(RuntimeError):  # source GPU annoncée mais aucune passe (trop peu d'images) : pas de coût nul
            lc.require_gpu_times("Perf: pass timers source=gpu\nPerf: passes total gpuMedianMs=0\n", "run")
        passes, total = lc.parse_passes(CPU_LOG)
        self.assertEqual(passes, {})

    def test_default_binary_follows_the_demo_project_name(self):
        with tempfile.TemporaryDirectory() as root:
            demo = Path(root) / "apps" / "demo"
            demo.mkdir(parents=True)
            (demo / "config.mk").write_text("PROJECT_NAME        ?= {{PROJECT_NAME}}\nPACKAGE ?= {{PROJECT_NAME_LOWER}}\n")
            self.assertEqual(lc.project_name(root, {}), "{{PROJECT_NAME}}")  # clone propre : le nom du modèle
            self.assertEqual(lc.project_name(root, {"PROJECT_NAME": "Env"}), "Env")  # l'environnement l'emporte sur `?=`
            (demo / "config.local.mk").write_text("# local\nPROJECT_NAME        := Orosmo   # démo\n")
            self.assertEqual(lc.project_name(root, {}), "Orosmo")
            self.assertEqual(lc.project_name(root, {"PROJECT_NAME": "Env"}), "Orosmo")  # `:=` remplace
            binary = lc.default_binary(root, {})
            self.assertEqual(binary.parent, Path(root) / "apps" / "demo" / "bin" / "release")
            self.assertTrue(binary.name.startswith("Orosmo"))
            (demo / "config.local.mk").write_text('export PROJECT_NAME = "Demo"\n')
            self.assertEqual(lc.project_name(root, {}), "Demo")  # `export`, guillemets retirés
            (demo / "config.local.mk").write_text("PROJECT_NAME := $(NAME)\n")
            warned = io.StringIO()
            with contextlib.redirect_stderr(warned):
                self.assertEqual(lc.project_name(root, {}), "{{PROJECT_NAME}}")  # valeur calculée par make : ignorée
            self.assertIn("--bin", warned.getvalue())  # ... avec un avertissement


def make_has_eval():
    """GNU make qui accepte `--eval` (3.82 ou plus ; macOS livre 3.81)."""
    if shutil.which("make") is None:
        return False
    try:
        proc = subprocess.run(["make", "-s", "-f", os.devnull, "--eval", "__probe: ; @echo ok", "__probe"],
                              capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.SubprocessError):
        return False
    return proc.returncode == 0 and proc.stdout.strip() == "ok"


class ProjectNameConditionalTest(unittest.TestCase):
    CONDITIONAL_MK = "ifneq ($(OS),Windows_NT)\nPROJECT_NAME := Orosmo\nelse\nPROJECT_NAME := OrosmoWindows\nendif\n"

    def demo(self, root):
        demo = Path(root) / "apps" / "demo"
        demo.mkdir(parents=True)
        (demo / "config.mk").write_text("PROJECT_NAME ?= Template\n")
        (demo / "config.local.mk").write_text(self.CONDITIONAL_MK)
        return demo

    def test_without_make_an_assignment_in_a_conditional_is_ignored_with_a_warning(self):
        with tempfile.TemporaryDirectory() as root:
            self.demo(root)  # pas de Makefile : lecture des fichiers
            warned = io.StringIO()
            with contextlib.redirect_stderr(warned):
                self.assertEqual(lc.project_name(root, {}), "Template")  # aucune branche choisie au hasard
            self.assertIn("condition", warned.getvalue())
            self.assertIn("--bin", warned.getvalue())

    def test_else_if_stays_in_the_same_conditional(self):
        with tempfile.TemporaryDirectory() as root:
            demo = self.demo(root)
            (demo / "config.local.mk").write_text("ifeq ($(A),1)\nPROJECT_NAME := One\nelse ifeq ($(A),2)\nPROJECT_NAME := Two\n"
                                                  "else\nPROJECT_NAME := Other\nendif\nPROJECT_NAME ?= After\n")
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(lc.project_name(root, {}), "Template")  # les trois branches ignorées, `?=` ensuite sans effet

    @unittest.skipUnless(make_has_eval(), "GNU make 3.82 ou plus absent (--eval)")
    def test_make_evaluates_the_conditionals(self):
        with tempfile.TemporaryDirectory() as root:
            demo = self.demo(root)
            (demo / "Makefile").write_text("include config.mk\n-include config.local.mk\nall:\n\t@true\n")
            environ = {key: value for key, value in os.environ.items() if key not in ("OS", "PROJECT_NAME")}
            self.assertEqual(lc.project_name(root, environ), "Orosmo")
            self.assertEqual(lc.project_name(root, dict(environ, OS="Windows_NT")), "OrosmoWindows")
            # Le nom de `make all-release`, même si l'environnement demande une autre construction.
            (demo / "config.local.mk").write_text("PROJECT_NAME = $(if $(filter release,$(BUILD_TYPE)),Orosmo,OrosmoDebug)\n")
            self.assertEqual(lc.project_name(root, dict(environ, BUILD_TYPE="debug")), "Orosmo")


if __name__ == "__main__":
    unittest.main()
