"""Tests de tools/lighting_costs.py (exécution : python3 -m unittest discover -s tests/tools)."""
import importlib.util, os, re, unittest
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
# Repli sans horodatages : la démo écrit des temps CPU, sous des clés `cpu…` (apps/demo/src/scene/lighting_scene.cpp).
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

    def test_isolated_turns_on_one_effect_at_a_time(self):
        configs = dict(lc.isolated_configs())
        self.assertEqual(list(configs)[0], "none")
        self.assertEqual(list(configs)[-1], "all")
        self.assertNotIn("on", configs["none"])
        self.assertNotIn("off", configs["all"])
        for effect in lc.EFFECTS:
            self.assertEqual(configs[effect].count("on"), 1)
            self.assertEqual(configs[effect][configs[effect].index("--" + effect) + 1], "on")
        text = lc.isolated_markdown("vulkan", {"none": ({"scene": 3.0}, 4.0), "ssr": ({"scene": 3.0, "post.ssr.trace": 2.0}, 6.0)}, "x")
        self.assertIn("| ssr | 6.00 | +2.00 | `post.ssr.trace` +2.00 |", text)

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

    def test_default_binary_is_the_name_the_root_makefile_gives_the_demo(self):
        # A158 point 3 : apps/demo/config.mk reste le modèle d'`orosmo init` ; le Makefile racine passe PROJECT_NAME=$(DEMO_NAME).
        makefile = Path(ROOT, "Makefile").read_text(encoding="utf-8")
        match = re.search(r"^DEMO_NAME\s*:?=\s*(\S+)", makefile, re.M)
        self.assertIsNotNone(match)
        self.assertEqual(match.group(1), lc.DEMO_NAME)
        self.assertIn("PROJECT_NAME=$(DEMO_NAME)", makefile)
        binary = lc.default_binary(ROOT)
        self.assertEqual(binary.parent, Path(ROOT) / "apps" / "demo" / "bin" / "release")
        self.assertEqual(binary.stem, "Orosmo")
        perf_spec = importlib.util.spec_from_file_location("perf_compare", os.path.join(ROOT, "tools", "perf_compare.py"))
        perf = importlib.util.module_from_spec(perf_spec); perf_spec.loader.exec_module(perf)
        self.assertEqual(perf.DEMO_NAME, lc.DEMO_NAME)


if __name__ == "__main__":
    unittest.main()
