import json
import runpy
import unittest
from pathlib import Path


summarize = runpy.run_path(str(Path(__file__).resolve().parents[1] / "tools" / "summarize-hook-events.py"))["summarize"]
END = 1797294021250


def event(kind, ms=END, **data):
    return json.dumps({"type": kind, "time_ms": ms, **data}).encode()


class HookEventSummaryTests(unittest.TestCase):
    def test_pending_stages_and_path_counts_never_expose_arbitrary_fields(self):
        report=summarize([
            event("menu.closed_pending",read_stage="reading",hook_tick_ms=1234567),
            event("menu.closed_pending",read_stage={"name":"private"}),
            event("menu.closed_pending",read_stage="private"),
            event("menu.closed_pending",read_stage="foreground"),
            event("menu.data_ready",checkpoint_ms=19,menu_path_reads=5,
                  heartbeat_ms=0,request_ms=4,cancel_ms=6,command_ms=9,reading_ack_ms=3),
            event("menu.data_ready",checkpoint_ms=-1,menu_path_reads=0),
            event("menu.data_ready",menu_path_reads=True),
        ],END)
        self.assertEqual(report["detail"]["closed_pending"],{"reading":1,"other":2,"foreground":1})
        self.assertEqual(report["detail"]["menu_path_reads"],{"used":1,"fallback":1})
        self.assertEqual(report["timings"]["checkpoint_ms"],{"samples":1,"p95":19,"max":19})
        for key,ms in dict(heartbeat_ms=0,request_ms=4,cancel_ms=6,command_ms=9,reading_ack_ms=3).items():
            self.assertEqual(report["timings"][key],{"samples":1,"p95":ms,"max":ms})
        self.assertNotIn("private",json.dumps(report))
        self.assertNotIn("1234567",json.dumps(report))

    def test_first_data_and_frame_are_separate_without_exporting_triggers(self):
        report=summarize([
            event("menu.e2e",e2e_ms=16,hook_tick_ms=1234567),
            event("menu.data_ready",data_ready_ms=48,after_publish_ms=31.5,hook_tick_ms=1234567,
                  plugin_selection_ms=14,selection_age_ms=9,packet_apply_ms=1.2,
                  selection_to_file_ms=2,file_to_poll_ms=4),
            event("menu.data_ready",data_ready_ms=-1,after_publish_ms=None),
        ],END)
        self.assertEqual(report["timings"]["e2e_ms"]["max"],16)
        self.assertEqual(report["timings"]["data_ready_ms"],{"samples":1,"p95":48,"max":48})
        self.assertEqual(report["timings"]["after_publish_ms"]["max"],31.5)
        self.assertEqual(report["timings"]["plugin_selection_ms"]["max"],14)
        self.assertEqual(report["timings"]["selection_age_ms"]["max"],9)
        self.assertEqual(report["timings"]["selection_to_file_ms"]["max"],2)
        self.assertEqual(report["timings"]["file_to_poll_ms"]["max"],4)
        self.assertEqual(report["timings"]["packet_apply_ms"]["max"],1.2)
        self.assertNotIn("1234567",json.dumps(report))

    def test_pairs_same_trigger_even_when_delivery_is_logged_first(self):
        events = []
        for index, (frame, data) in enumerate([(16, 78), (0, 203), (16, 16), (31, 16)]):
            key = {"epoch": 1, "hook_tick_ms": 8123456 + index}
            events.extend([event("menu.data_ready", data_ready_ms=data, **key),
                           event("menu.e2e", ms=END-1, e2e_ms=frame, **key)])
        result = summarize(reversed(events), END)
        paired = result["menu_pairs"]
        self.assertEqual(paired["matched"], 4)
        self.assertEqual(paired["same_tick"], 1)
        self.assertEqual(paired["data_after_frame_ms"], {"samples": 2, "p95": 203, "max": 203})
        self.assertEqual(paired["frame_after_data_ms"], {"samples": 1, "p95": 15, "max": 15})
        self.assertNotIn("8123456", json.dumps(result))

    def test_no_pair_for_reused_epoch_duplicates_or_invalid_timing(self):
        def row(kind, epoch, tick, elapsed=16, when=END):
            field = "e2e_ms" if kind == "menu.e2e" else "data_ready_ms"
            return event(kind, ms=when, epoch=epoch, hook_tick_ms=tick, **{field: elapsed})
        frame, data = "menu.e2e", "menu.data_ready"
        result = summarize([
            row(frame, 1, 1), row(data, 1, 2),
            row(frame, 2, 3), row(data, 3, 3),
            row(frame, 4, 4), row(data, 4, 4), row(data, 4, 4),
            row(frame, 5, 5), row(data, 5, 5, when=END - 60000),
            row(frame, 6, 6), row(data, 6, 6, elapsed=True),
            row(frame, 7, 7, elapsed=60000), row(data, 7, 7),
            row(frame, 8, True), row(data, 8, 1),
            row(frame, 9, 9), row(data, 9, 9, when=END + 1),
        ], END)
        paired = result["menu_pairs"]
        self.assertEqual(paired["matched"], 0)
        self.assertEqual(paired["unmatched_frames"], 8)
        self.assertEqual(paired["unmatched_deliveries"], 8)
        self.assertEqual(paired["data_after_frame_ms"], {"samples": 0})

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
