"""Tests de tools/lighting_costs.py (exécution : python3 -m unittest discover -s tests/tools)."""
import importlib.util, os, unittest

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


if __name__ == "__main__":
    unittest.main()
