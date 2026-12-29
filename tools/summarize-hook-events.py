"""Summarize a local hook-events.jsonl without exporting input or process details."""

import argparse
import json
import math
import time
from collections import Counter, defaultdict
from datetime import datetime, timedelta, timezone
from pathlib import Path


CST = timezone(timedelta(hours=8))
DAY_MS = 86_400_000
KINDS = {
    "hook.deaf", "hook.deaf_blocked", "hook.missed_in_ps", "hook.reconciled",
    "hook.renew_failed", "hook.restart", "hook.external_slow", "hook.dropped",
    "hook.slow_callback", "hook.caps_leaked", "hook.caps_restore_sent",
    "hook.integrity_mismatch", "menu.e2e", "menu.stall", "menu.unresponsive",
    "menu.show_blocked", "menu.data_ready",
}
KEYS = {9: "Tab", 13: "Enter", 20: "CapsLock", 27: "Esc", 113: "F2", 116: "F5"}


def timestamp(ms):
    return datetime.fromtimestamp(ms / 1000, CST).isoformat(timespec="milliseconds")


def timing(values):
    if not values:
        return {"samples": 0}
    values.sort()
    return {"samples": len(values), "p95": values[(95 * len(values) - 1) // 100], "max": values[-1]}


def duration(value):
    return (type(value) is int or (type(value) is float and math.isfinite(value))) and value >= 0


def summarize(lines, end_ms, days=7):
    start_ms = end_ms - days * DAY_MS
    counts = Counter()
    daily = defaultdict(Counter)
    detail = defaultdict(Counter)
    metrics = defaultdict(list)
    foreground = set()
    invalid = outside = 0
    first = last = None
    for line in lines:
        try:
            row = json.loads(line)
        except (ValueError, RecursionError):
            invalid += 1
            continue
        ms = row.get("time_ms") if isinstance(row, dict) else None
        if type(ms) is not int or not isinstance(row.get("type"), str):
            invalid += 1
            continue
        if not start_ms < ms <= end_ms:
            outside += 1
            continue
        first = ms if first is None else min(first, ms)
        last = ms if last is None else max(last, ms)
        kind = row["type"] if row["type"] in KINDS else "other"
        counts[kind] += 1
        daily[timestamp(ms)[:10]][kind] += 1
        fields = ()
        if kind == "hook.deaf":
            level = row.get("level")
            detail["deaf_level"][str(level) if type(level) is int and level in (1, 2) else "unknown"] += 1
            for key in ("renew_ok", "process_scope"):
                flag = row.get(key)
                detail["deaf_" + key][str(flag) if type(flag) is bool else "unknown"] += 1
        elif kind == "hook.missed_in_ps":
            vk = row.get("vk")
            detail["unclaimed_keys"][KEYS.get(vk, "other") if type(vk) is int else "unknown"] += 1
            flag = row.get("renew_requested")
            detail["renew_requested"][str(flag) if type(flag) is bool else "unknown"] += 1
        elif kind in ("hook.reconciled", "hook.restart"):
            reason = row.get("reason")
            known = ("idle-reconcile", "deaf", "process-exited", "deaf-level-2")
            detail[kind][reason if reason in known else "other"] += 1
        elif kind == "hook.external_slow":
            name = row.get("foreground_process")
            if isinstance(name, str) and name.strip():
                foreground.add(name.strip().casefold())
            fields = ("peak_ms",)
        elif kind == "hook.slow_callback":
            # Peaks in the same health interval may overlap. Do not add them.
            fields = ("callback_peak_us", "next_hook_peak_us", "hook_thread_gap_ms",
                      "hook_gap_in_next_ms", "hook_gap_other_ms", "control_thread_gap_ms")
            for key in fields:
                value = row.get(key)
                if duration(value) and value > (50_000 if key.endswith("_us") else 50):
                    detail["intervals_over_50ms"][key] += 1
        elif kind == "menu.e2e":
            fields = ("e2e_ms", "setup_ms", "show_ms")
        elif kind == "menu.data_ready":
            fields = ("data_ready_ms", "after_publish_ms")
        elif kind == "menu.stall":
            fields = ("total_ms", "pump_ms")
        for key in fields:
            value = row.get(key)
            samples = metrics[key]
            if duration(value):
                samples.append(value)

    return {
        "start_exclusive": timestamp(start_ms), "end_inclusive": timestamp(end_ms),
        "first_event": timestamp(first) if first is not None else None,
        "last_event": timestamp(last) if last is not None else None,
        "invalid_lines": invalid, "outside_window": outside,
        "counts": counts, "daily": daily, "detail": detail,
        "external_alert_distinct_foreground_names": len(foreground),
        "timings": {key: timing(values) for key, values in metrics.items()},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--days", type=int, default=7)
    parser.add_argument("--end-ms", type=int, default=time.time_ns() // 1_000_000)
    args = parser.parse_args()
    if not 1 <= args.days <= 366 or not 0 <= args.end_ms < 253_402_272_000_000:
        parser.error("Expected 1–366 days and an epoch timestamp in milliseconds.")
    with args.log.open("rb") as stream:
        report = summarize(stream, args.end_ms, args.days)
    print(json.dumps(report, indent=2, sort_keys=True))
    if not report["counts"]:
        raise SystemExit("No events in this window.")


if __name__ == "__main__":
    main()
