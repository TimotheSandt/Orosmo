"""tools/addon_cost.py (MOD-10, `make addon-cost`) : la copie du bloom du moteur dans un addon, la comparaison des instructions, les
écarts. La mesure elle-même demande un GPU et reste une commande."""

import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import addon_cost  # noqa: E402

LISTING = """
bloom.o:     file format elf64-x86-64

Disassembly of section .text:

0000000000000000 <orosmo::renderer::BloomFeature::declare(orosmo::renderer::RenderGraphBuilder&)>:
   0:\tendbr64
   4:\tlea    -0x1514(%rip),%rdx        # 10 <orosmo::renderer::BloomFeature::other()>
   b:\tmovabs $0x6f6c622e74736f70,%rax
  15:\tjmp    1a <orosmo::renderer::BloomFeature::declare(orosmo::renderer::RenderGraphBuilder&)+0x1a>
  1a:\tcall   1f <helper()>
\t\t\t1b: R_X86_64_PLT32\t.text+0x450

Disassembly of section .text.other:

0000000000000000 <helper()>:
   0:\tret
"""


class AddonCost(unittest.TestCase):
    def test_the_bloom_of_the_engine_is_copied(self):
        # Échoue si le bloom du moteur change au point que l'outil ne sait plus le recopier.
        with tempfile.TemporaryDirectory() as directory:
            project = pathlib.Path(directory)
            addon_cost.copy_addon(project)
            addon = project / "addons/bloom-copy"
            source = (addon / "src/bloom.cpp").read_text(encoding="utf-8")
            header = (addon / "include/bloom_copy.hpp").read_text(encoding="utf-8")
            self.assertIn("namespace orosmo::bloom_copy\n{", source)
            self.assertIn("BloomFeature::declare(", source)
            self.assertNotIn('"post.bloom', source + header)
            self.assertEqual(header.count("class BloomFeature"), 1)
            self.assertNotIn("class TonemapFeature", header)
            self.assertIn('#include "post/post_common.glsl"', (addon / "shaders/bloom_down.frag").read_text(encoding="utf-8"))
            before = (addon / "src/bloom.cpp").stat().st_mtime_ns
            addon_cost.copy_addon(project)
            self.assertEqual((addon / "src/bloom.cpp").stat().st_mtime_ns, before)
        with self.assertRaises(ValueError):
            addon_cost.copied_source("int main() {}")
        with self.assertRaises(ValueError):
            addon_cost.copied_header("struct BloomSettings\n{\n};\n")

    def test_addresses_and_names_do_not_count_but_instructions_do(self):
        engine = addon_cost.functions(LISTING)
        self.assertEqual([len(body) for body in engine.values()], [6])
        moved = (LISTING.replace("orosmo::renderer::BloomFeature", "orosmo::bloom_copy::BloomFeature").replace("-0x1514", "-0x1434")
                 .replace("74736f70", "79706f63").replace(".text+0x450", ".text+0x4a0").replace("  1a:\tcall   1f", "  1a:\tcall   2f"))
        self.assertEqual(addon_cost.functions(moved), engine)
        self.assertNotEqual(addon_cost.functions(LISTING.replace("endbr64", "nop")), engine)
        self.assertNotEqual(addon_cost.functions(LISTING.replace("+0x1a>\n  1a", "+0x4>\n  1a")), engine)

    def test_the_difference_is_told_with_its_interval(self):
        same = addon_cost.row("t", [1.0, 1.2, 0.9, 1.1], [1.1, 1.1, 1.0, 1.0])
        self.assertTrue(same["noise"])
        self.assertAlmostEqual(same["difference"], 0.0)
        slower = addon_cost.row("t", [1.0, 1.2, 0.9, 1.1], [1.5, 1.71, 1.4, 1.6])
        self.assertFalse(slower["noise"])
        self.assertAlmostEqual(slower["difference"], 0.5025)
        # Écarts 0,50 0,51 0,50 0,50 : écart type 0,005, t = 3,182 pour 3 degrés de liberté.
        self.assertAlmostEqual(slower["interval"], 3.182 * 0.005 / 2)
        self.assertIn("mesurable", addon_cost.table([slower])[-1])
        self.assertIn("dans le bruit", addon_cost.table([same])[-1])

    def test_the_quantile_of_student_is_right_beyond_the_table(self):
        for degrees, expected in ((3, 3.182), (10, 2.228), (11, 2.201), (16, 2.120), (30, 2.042), (120, 1.980)):
            self.assertAlmostEqual(addon_cost.student(degrees), expected, delta=0.001)

    def test_a_report_without_measured_frames_is_refused(self):
        times = lambda n: {"median": 0.0, "samples": n}
        report = {"gpuTimers": True, "cpuWorkMs": times(5), "passes": [{"name": "scene", "cpuMs": times(0), "gpuMs": times(0)},
                                                                      {"name": "post.bloom.up0", "cpuMs": times(5), "gpuMs": times(5)}]}
        self.assertTrue(addon_cost.measured(report))
        self.assertFalse(addon_cost.measured(dict(report, cpuWorkMs=times(0))))
        report["passes"][1]["gpuMs"] = times(0)
        self.assertFalse(addon_cost.measured(report))
        self.assertTrue(addon_cost.measured(dict(report, gpuTimers=False)))

    def test_only_the_passes_of_the_effect_are_added(self):
        times = lambda ms: {"median": ms}
        report = {"gpuTimers": True, "passes": [{"name": n, "cpuMs": times(1.0), "gpuMs": times(g)}
                                                for n, g in (("scene", 9.0), ("post.bloom.down0", 0.5), ("post.bloom.up0", 0.25), ("copy.bloom.up0", 4.0))]}
        self.assertEqual(addon_cost.effect(report, "post.bloom", "gpuMs"), 0.75)
        self.assertEqual(addon_cost.effect(report, "copy.bloom", "cpuMs"), 1.0)
        self.assertIsNone(addon_cost.effect(dict(report, gpuTimers=False), "post.bloom", "gpuMs"))


if __name__ == "__main__":
    unittest.main()
