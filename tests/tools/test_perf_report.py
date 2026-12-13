"""Tests de tools/perf_report.py (exécution : python3 -m unittest discover -s tests/tools)."""
import contextlib, importlib.util, io, json, os, tempfile, unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
spec = importlib.util.spec_from_file_location("perf_report", os.path.join(ROOT, "tools", "perf_report.py"))
pr = importlib.util.module_from_spec(spec); spec.loader.exec_module(pr)


def report(frame, gpu=True, api="vulkan"):
    stat = lambda m: {"samples": 10, "median": m, "p95": m * 1.5, "min": m, "max": m * 2, "mean": m}
    return {
        "format": "orosmo-perf-report", "version": 1, "program": "demo", "scene": "default", "api": api, "device": "GPU",
        "driver": "1", "resolution": {"width": 1920, "height": 1080}, "headless": True, "vsync": False,
        "options": {"shadows": "on"}, "frames": {"total": 40, "warmup": 10, "measured": 30}, "gpuTimers": gpu,
        "frameMs": stat(frame), "cpuWorkMs": stat(frame / 2), "drawCalls": stat(12), "dispatches": stat(0),
        "passes": [{"name": "scene", "cpuMs": stat(0.1), "gpuMs": stat(3.0) if gpu else None},
                   {"name": "ui", "cpuMs": stat(0.05), "gpuMs": stat(0.5) if gpu else None}],
        "passesTotal": {"cpuMedianMs": 0.15, "gpuMedianMs": 3.5 if gpu else None},
        "memory": {"totalBytes": 3 * 1024 * 1024, "allocations": 4, "heaps": [],
                   "categories": [{"name": "buffer", "bytes": 1024 * 1024, "allocations": 2, "peakBytes": 0},
                                  {"name": "renderTarget", "bytes": 2 * 1024 * 1024, "allocations": 2, "peakBytes": 0}]},
    }


class PerfReport(unittest.TestCase):
    def write(self, directory, name, content):
        path = os.path.join(directory, name)
        with open(path, "w", encoding="utf-8") as stream:
            json.dump(content, stream)
        return path

    def test_runs_of_one_configuration_give_one_row_with_the_median(self):
        rows = [pr.summary([report(10.0), report(12.0), report(20.0)])]
        self.assertEqual(rows[0]["frame"], 12.0)
        self.assertEqual(rows[0]["runs"], 3)
        self.assertEqual(rows[0]["memory"], 3.0)
        self.assertEqual(rows[0]["targets"], 2.0)
        table = pr.main_table(rows)
        self.assertIn("| default | vulkan | 1920x1080 | 12.00 |", table)

    def test_peak_of_the_total_is_shown_and_older_reports_show_a_dash(self):
        # M10 bis L20 (A157 point 1) : `memory.peakTotalBytes`, colonne « Pic (Mio) » ; un rapport sans la clé (L15) : « — ».
        with_peak = report(10.0)
        with_peak["memory"]["peakTotalBytes"] = 5 * 1024 * 1024
        row = pr.summary([with_peak])
        self.assertEqual(row["peak"], 5.0)
        table = pr.main_table([row])
        self.assertIn("| Mémoire (Mio) | Pic (Mio) | dont cibles (Mio) |", table)
        self.assertIn("| 3.0 | 5.0 | 2.0 | 1 |", table)
        older = pr.summary([report(10.0)])
        self.assertIsNone(older["peak"])
        self.assertIn("| 3.0 | — | 2.0 | 1 |", pr.main_table([older]))

    def test_measurement_conditions_are_part_of_the_configuration(self):
        # Revue de la PR #153 : vsync, mode sans fenêtre, GPU et pilote séparent les rapports ; les répétitions restent réunies.
        base = report(10.0)
        self.assertEqual(pr.key(base), pr.key(report(12.0)))
        for field, value in (("vsync", True), ("headless", False), ("device", "Other GPU"), ("driver", "2")):
            other = report(10.0)
            other[field] = value
            self.assertNotEqual(pr.key(base), pr.key(other), field)

    def test_cpu_only_reports_show_no_gpu_time(self):
        row = pr.summary([report(10.0, gpu=False)])
        self.assertIsNone(row["gpu"])
        self.assertIn("| — |", pr.main_table([row]))
        self.assertIn("| scene | — | — | 0.100 |", pr.passes_table(report(10.0, gpu=False)))

    def test_passes_sorted_by_gpu_cost_and_cut(self):
        table = pr.passes_table(report(10.0), top=1)
        self.assertIn("| scene | 3.000 |", table)
        self.assertNotIn("| ui |", table)

    def test_cli_groups_by_configuration_and_refuses_other_files(self):
        with tempfile.TemporaryDirectory() as directory:
            a = self.write(directory, "a.json", report(10.0))
            b = self.write(directory, "b.json", report(14.0, api="opengl"))
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(pr.main([a, b, "--passes"]), 0)
            self.assertEqual(out.getvalue().count("| default |"), 2)
            bad = self.write(directory, "bad.json", {"format": "other"})
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                self.assertEqual(pr.main([bad]), 1)
            self.assertIn("not an orosmo-perf-report", err.getvalue())
            # JSON valide qui n'est pas un objet, et --top qui n'est pas positif : refusés proprement.
            listed = self.write(directory, "list.json", [1, 2])
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(pr.main([listed]), 1)
                with self.assertRaises(SystemExit):
                    pr.main([a, "--top", "0"])

    def test_configurations_of_one_scene_are_named_by_their_differing_options(self):
        # M10 bis L21 : la cour avec et sans HUD (même scène « default ») donne deux lignes qu'on distingue.
        hud, off, other = report(10.0), report(12.0), report(9.0)
        hud["options"] = {"shadows": "on", "ui": "hud"}
        off["options"] = {"shadows": "on", "ui": "off"}
        other["scene"] = "valley"
        groups = {pr.key(r): [r] for r in (hud, off, other)}
        names = pr.labels(groups)
        self.assertEqual(sorted(names.values()), ["default (ui=hud)", "default (ui=off)", "valley"])
        with tempfile.TemporaryDirectory() as directory:
            paths = [self.write(directory, f"{i}.json", r) for i, r in enumerate((hud, off, other))]
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(pr.main(paths + ["--passes"]), 0)
            self.assertIn("| default (ui=hud) | vulkan |", out.getvalue())
            self.assertIn("default (ui=off) · vulkan · 1920x1080", out.getvalue())
            self.assertIn("| valley | vulkan |", out.getvalue())


if __name__ == "__main__":
    unittest.main()
