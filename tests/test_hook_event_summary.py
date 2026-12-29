import json
import runpy
import unittest
from pathlib import Path


summarize = runpy.run_path(str(Path(__file__).resolve().parents[1] / "tools" / "summarize-hook-events.py"))["summarize"]
END = 1797294021250


def event(kind, ms=END, **data):
    return json.dumps({"type": kind, "time_ms": ms, **data}).encode()


class HookEventSummaryTests(unittest.TestCase):
    def test_first_data_and_frame_are_separate_without_exporting_triggers(self):
        report=summarize([
            event("menu.e2e",e2e_ms=16,hook_tick_ms=1234567),
            event("menu.data_ready",data_ready_ms=48,after_publish_ms=31.5,hook_tick_ms=1234567),
            event("menu.data_ready",data_ready_ms=-1,after_publish_ms=None),
        ],END)
        self.assertEqual(report["timings"]["e2e_ms"]["max"],16)
        self.assertEqual(report["timings"]["data_ready_ms"],{"samples":1,"p95":48,"max":48})
        self.assertEqual(report["timings"]["after_publish_ms"]["max"],31.5)
        self.assertNotIn("1234567",json.dumps(report))

    def test_window_and_incomplete_last_line(self):
        start = END - 86400000
        report = summarize([
            event("hook.deaf", END + 1), event("hook.deaf", start),
            event("hook.restart"), event("hook.restart", start + 1),
            b'{"type":', b"[]", b"\xff", event("hook.restart", True),
        ], END, days=1)
        self.assertEqual(report["invalid_lines"], 4)
        self.assertEqual(report["outside_window"], 2)
        self.assertEqual(report["counts"], {"hook.restart": 2})
        self.assertEqual(report["first_event"], "2026-12-14T08:20:21.251+08:00")
        self.assertEqual(report["last_event"], "2026-12-15T08:20:21.250+08:00")
        self.assertIsNone(summarize([], END)["first_event"])

    def test_counts_and_privacy(self):
        report = summarize([
            event("hook.missed_in_ps", vk=9, renew_requested=True),
            event("hook.missed_in_ps", vk=65, key="private"),
            event("hook.deaf", level=2, renew_ok=False, process_scope=False),
            event("hook.reconciled", reason="idle-reconcile"),
            event("hook.reconciled", reason="private"),
            event("hook.external_slow", foreground_process="private.exe"),
            event("hook.external_slow", foreground_process="PRIVATE.EXE"),
            event("private"),
        ], END)
        self.assertNotIn("private", json.dumps(report).lower())
        self.assertEqual(report["external_alert_distinct_foreground_names"], 1)
        self.assertEqual(report["detail"]["unclaimed_keys"], {"Tab": 1, "other": 1})
        self.assertEqual(report["detail"]["deaf_renew_ok"], {"False": 1})
        self.assertEqual(report["detail"]["renew_requested"], {"True": 1, "unknown": 1})
        self.assertEqual(report["detail"]["hook.reconciled"]["idle-reconcile"], 1)

    def test_timings_keep_decimals_and_overlap_without_inventing_missing_samples(self):
        report = summarize([
            event("hook.slow_callback", callback_peak_us=50000, next_hook_peak_us=50001,
                  hook_thread_gap_ms=100),
            event("menu.e2e", e2e_ms=None, setup_ms=2.3, show_ms=True),
            event("menu.e2e", e2e_ms=-1, setup_ms=float("inf")),
            *[event("menu.e2e", e2e_ms=i) for i in range(20)],
        ], END)
        self.assertEqual(report["detail"]["intervals_over_50ms"],
                         {"next_hook_peak_us": 1, "hook_thread_gap_ms": 1})
        self.assertEqual(report["timings"]["e2e_ms"], {"samples": 20, "p95": 18, "max": 19})
        self.assertEqual(report["timings"]["setup_ms"], {"samples": 1, "p95": 2.3, "max": 2.3})
        self.assertEqual(report["timings"]["show_ms"], {"samples": 0})
