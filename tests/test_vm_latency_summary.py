import runpy
import unittest
from pathlib import Path


summary = runpy.run_path(str(Path(__file__).resolve().parents[1] / "tools" / "summarize-vm-latency.py"))


def report():
    def case(start):
        return {"samples": [
            dict(request=f"7-{start}", wall_ms=220.5, dispatch_ms=16, start_ms=80, pre_ms=16,
                 action_ms=15, post_ms=0, reply_ms=110, native_ms=111, ps_am_ms=290),
            dict(request=f"7-{start+1}", wall_ms=201, dispatch_ms=30, start_ms=45, pre_ms=0,
                 action_ms=60, post_ms=0, reply_ms=125, native_ms=126, ps_am_ms=240),
        ]}

    profiles = [dict(mode=mode, tab={"samples": [80, 65]},
                     cases={"single": case(n), "select_above": case(n+2), "select_below": case(n+4)})
                for n, mode in [(10, "LowCpu"), (20, "Normal")]]
    return dict(machine="PS-QA-22", package_sha256="f"*64, run="test", repeats=2,
                measure_menu=True, psd_sha256="basic-3", results=[
                    dict(uxp_session="session", backend="1", uxp="2", ps_version="24.0.1",
                         psd_sha256="basic-3", layer_count=3, document_id=59, profiles=profiles,
                         integrity=dict.fromkeys(("backend", "hotkey", "menu", "ps"), 8192),
                         restored=True, closed=True, pids={"hotkey": 7})])


class LatencySummaryTests(unittest.TestCase):
    def test_idle_and_operation_counters_are_separate_and_keep_signed_memory_change(self):
        doc = report()
        doc["idle_seconds"] = 10
        run = doc["results"][0]
        run["pids"].update(ps=3, backend=4, menu=5)

        def sample(tick, cpu, private):
            return dict(tick=tick, **{k: dict(pid=v, cpu_ms=cpu, private_bytes=private,
                                              working_set_bytes=2000) for k, v in run["pids"].items()})

        for profile in run["profiles"]:
            profile["idle"] = dict(samples=[sample(1, 10, 3000), sample(5001, 11, 3400), sample(10001, 14, 2800)])
            profile["memory_after"] = sample(20001, 54, 4000)
        result = summary["summarize"](doc)["profiles"][0]["resources"]["ps"]
        self.assertEqual(result["idle_cpu_ms"], 4)
        self.assertEqual(result["idle_interval_cpu_ms"]["median"], 2)
        self.assertEqual(result["operations_cpu_ms"], 40)
        self.assertEqual(result["private_bytes"]["idle_delta"], -200)
        self.assertEqual(result["private_bytes"]["idle_peak"], 3400)
        self.assertNotIn("after_last_menu_cpu_ms", result)
        pairs = [{"memory_closed": sample(11001, 24, 3000)}, {"memory_closed": sample(12001, 27, 3100)}]
        with_menu = dict(profile, tab={"pairs": pairs})
        result = summary["resources"](with_menu, run["pids"], 10)["ps"]
        self.assertEqual(result["through_last_menu_cpu_ms"], 13)
        self.assertEqual(result["after_last_menu_cpu_ms"], 27)
        pairs[1]["memory_closed"]["tick"] = 11000
        with self.assertRaisesRegex(ValueError, "sample order"):
            summary["resources"](with_menu, run["pids"], 10)
        for field, bad in (("pid", 8), ("cpu_ms", 15), ("working_set_bytes", 0), ("private_bytes", True)):
            row = profile["idle"]["samples"][1]["ps"]
            old, row[field] = row[field], bad
            with self.subTest(field=field), self.assertRaises(ValueError):
                summary["summarize"](doc)
            row[field] = old
        profile["idle"]["samples"][-1]["tick"] = 9999
        with self.assertRaisesRegex(ValueError, "short idle"):
            summary["summarize"](doc)

    def test_present_and_data_are_paired_and_distinct_from_legacy_screen_timing(self):
        doc = report()
        for i, profile in enumerate(doc["results"][0]["profiles"]):
            tab = profile["tab"]
            tab.update(timing="hook_to_present", pairs=[])
            for j, ms in enumerate(tab["samples"]):
                identity = dict(epoch=j+1, hook_tick_ms=100*i+j+1)
                tab["pairs"].append(dict(frame=dict(type="menu.e2e", e2e_ms=ms, **identity),
                                         data=dict(type="menu.data_ready", data_ready_ms=ms+10, **identity)))
        low = summary["summarize"](doc)["profiles"][0]
        self.assertNotIn("tab_frame_ms", low)
        self.assertEqual(low["tab_present_ms"]["median"], 72.5)
        self.assertEqual(low["tab_data_ready_ms"]["median"], 82.5)
        for field, wrong in (("hook_tick_ms", 1), ("epoch", 7), ("data_ready_ms", None)):
            data = tab["pairs"][0]["data"]
            before = data[field]
            data[field] = wrong
            with self.assertRaises(ValueError):
                summary["summarize"](doc)
            data[field] = before

    def test_cumulative_timestamps_and_real_slowest_trace(self):
        low, normal = summary["summarize"](report())["profiles"]
        self.assertEqual(low["tab_frame_ms"], dict(n=2, median=72.5, p95=80, max=80))
        case = low["cases"]["single"]
        slow = case["slowest"]
        self.assertEqual(slow["request"], "7-10")
        self.assertEqual(slow["entry_delta_ms"], 64)
        self.assertEqual(slow["return_delta_ms"], -1)
        self.assertEqual(slow["finish_ms"], 1)
        self.assertEqual(slow["action_ms"], 15)
        self.assertEqual(case["timings"]["action_ms"]["max"], 60)
        self.assertEqual(normal["cases"]["single"]["slowest"]["request"], "7-20")
        self.assertEqual(low["mix"]["entry_delta_ms"]["n"], 6)
        self.assertEqual(low["longest_entry"]["request"], "7-10")
        self.assertNotIn("ps_am_ms", normal["cases"]["select_below"]["timings"])

    def test_rejects_malformed_timing_or_cross_profile_reuse(self):
        for key, bad in (("action_ms", True), ("pre_ms", float("nan")), ("post_ms", -1),
                         ("dispatch_ms", 120), ("reply_ms", 150), ("request", "7-10"), ("request", "8-10")):
            with self.subTest(key=key, bad=bad), self.assertRaises(ValueError):
                doc = report()
                doc["results"][0]["profiles"][1]["cases"]["single"]["samples"][0][key] = bad
                summary["summarize"](doc)

    def test_rejects_partial_or_mismatched_run(self):
        for key, value in (("restored", False), ("closed", False), ("failure", "timeout"),
                           ("profiles", []), ("psd_sha256", "other"), ("uxp_session", ""), ("integrity", {})):
            with self.subTest(key=key), self.assertRaises(ValueError):
                doc = report()
                doc["results"][0][key] = value
                summary["summarize"](doc)

    def test_no_phantom_tab_samples(self):
        doc = report()
        doc["measure_menu"] = False
        for profile in doc["results"][0]["profiles"]:
            del profile["tab"]
        self.assertTrue(all("tab_frame_ms" not in r for r in summary["summarize"](doc)["profiles"]))

    def test_real_psd_requires_source_verification(self):
        doc = report()
        doc["psd_sha256"] = doc["results"][0]["psd_sha256"] = "a"*64
        with self.assertRaisesRegex(ValueError, "source PSD"):
            summary["summarize"](doc)

    def test_percentile_uses_nearest_rank(self):
        self.assertEqual(summary["stats"](range(1, 21)), dict(n=20, median=10.5, p95=19, max=20))
