"""Break down verified vm-real-psd-bench / vm-acceptance reports without rerunning PS."""

import argparse
import json
import math
import re
from pathlib import Path
from statistics import median


PASTE = {"single", "same_group", "cross_group"}
BASIC = {"single", "select_above", "select_below"}
FULL = BASIC | PASTE | {"extend_above", "extend_below"}
TIMES = ("wall_ms", "native_ms", "dispatch_ms", "start_ms", "pre_ms", "action_ms", "post_ms", "reply_ms")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def duration(value):
    require(type(value) in (float, int) and math.isfinite(value) and value >= 0, "invalid timing")
    return value


def stats(values):
    ordered = sorted(values)
    n = len(ordered)
    return {"n": n, "median": median(ordered), "p95": ordered[(95 * n - 1) // 100], "max": ordered[-1]}


def resources(profile, pids, seconds):
    """Process counters cover real elapsed intervals, including Photoshop's own work."""
    samples = profile["idle"]["samples"]
    require(len(samples) >= 2, "missing idle samples")
    pairs = profile.get("tab", {}).get("pairs", [])
    points = samples + [pair["memory_closed"] for pair in pairs] + [profile["memory_after"]]
    ticks = [duration(p["tick"]) for p in points]
    require(all(a < b for a, b in zip(ticks, ticks[1:])), "invalid process sample order")
    elapsed = samples[-1]["tick"] - samples[0]["tick"]
    require(elapsed >= seconds * 1000, "short idle interval")
    result = {"idle_ms": elapsed, "operations_ms": ticks[-1] - samples[-1]["tick"]}
    for role in ("ps", "backend", "menu", "hotkey"):
        pid = pids[role]
        rows = [p[role] for p in points]
        require(type(pid) is int and pid > 0 and all(row["pid"] == pid for row in rows), "PID changed")
        cpu = [duration(row["cpu_ms"]) for row in rows]
        require(all(a <= b for a, b in zip(cpu, cpu[1:])), "CPU time decreased")
        end = len(samples) - 1
        counters = {"idle_cpu_ms": cpu[end] - cpu[0],
                    "operations_cpu_ms": cpu[-1] - cpu[end],
                    "idle_interval_cpu_ms": stats(cpu[i+1] - cpu[i] for i in range(end))}
        if pairs:
            counters["through_last_menu_cpu_ms"] = cpu[-2] - cpu[end]
            counters["after_last_menu_cpu_ms"] = cpu[-1] - cpu[-2]
        for field in ("private_bytes", "working_set_bytes"):
            values = [row[field] for row in rows]
            require(all(type(value) is int and value > 0 for value in values), "invalid memory sample")
            counters[field] = {"idle_start": values[0], "idle_end": values[end],
                               "idle_delta": values[end] - values[0], "idle_peak": max(values[:end+1]),
                               "operations_end": values[-1]}
        result[role] = counters
    return result


def phases(sample, paste):
    row = {key: duration(sample[key]) for key in TIMES}
    if paste:
        # The separate Action Manager control runs after undo, outside wall_ms.
        row["ps_am_ms"] = duration(sample["ps_am_ms"])
    require(row["dispatch_ms"] <= row["reply_ms"] <= row["native_ms"], "native clock order")
    # DirectStyle.h measures from key down. The JSX reports elapsed time from
    # the same origin via its deadline, not a duration from COM dispatch.
    # Keep signed residuals: GetTickCount64 and the JSX Date clock can differ.
    row["entry_delta_ms"] = row["start_ms"] - row["dispatch_ms"]
    row["return_delta_ms"] = row["reply_ms"] - sum(row[k] for k in ("start_ms", "pre_ms", "action_ms", "post_ms"))
    row["finish_ms"] = row["native_ms"] - row["reply_ms"]
    return row


def summarize(report):
    require(report["machine"] == "PS-QA-22" and report["results"], "missing guest results")
    require(type(report["measure_menu"]) is bool and report["run"], "missing run metadata")
    require(re.fullmatch("[a-fA-F0-9]{64}", report["package_sha256"]), "invalid package")
    fixture = report["psd_sha256"]
    if fixture not in ("basic-3", "synthetic-256"):
        require(re.fullmatch("[a-fA-F0-9]{64}", fixture) and report.get("source_unchanged") is True,
                "unverified source PSD")
    repeats = report["repeats"]
    require(type(repeats) is int and 1 <= repeats <= 10, "invalid repeats")
    seconds = report.get("idle_seconds", 0)
    require(type(seconds) is int and 0 <= seconds <= 600, "invalid idle duration")
    sessions, results = set(), []
    for run in report["results"]:
        session = run["uxp_session"]
        require(isinstance(session, str) and session.strip() and session not in sessions and run["psd_sha256"] == fixture,
                "session or fixture mismatch")
        sessions.add(session)
        require(run["integrity"] == dict.fromkeys(("backend", "hotkey", "menu", "ps"), 8192), "integrity mismatch")
        require(run["document_id"] > 0 and run["layer_count"] > 0 and run["ps_version"] and run["uxp"] and run["backend"],
                "missing target or version")
        require(run["restored"] is True and run["closed"] is True and not run.get("failure"), "incomplete run")
        require([p["mode"] for p in run["profiles"]] == ["LowCpu", "Normal"], "incomplete profiles")
        pid = run["pids"]["hotkey"]
        require(type(pid) is int and pid > 0, "invalid hotkey PID")
        requests = set()
        menu_ticks = set()
        for profile in run["profiles"]:
            result = {k: run[k] for k in ("backend", "uxp", "ps_version", "layer_count")}
            result.update(mode=profile["mode"], cases={})
            if seconds:
                result["resources"] = resources(profile, run["pids"], seconds)
            if report["measure_menu"]:
                probe = profile["tab"]
                tab = probe["samples"]
                require(len(tab) >= repeats, "incomplete Tab samples")
                if "timing" not in probe and "pairs" not in probe:
                    # Older reports measured observed changes on the desktop.
                    result["tab_frame_ms"] = stats(duration(t) for t in tab)
                else:
                    require(probe.get("timing") == "hook_to_present" and len(probe["pairs"]) == len(tab),
                            "incomplete Tab pairs")
                    ready = []
                    for elapsed, pair in zip(tab, probe["pairs"]):
                        frame, data = pair["frame"], pair["data"]
                        tick = frame["hook_tick_ms"]
                        require(frame["type"] == "menu.e2e" and data["type"] == "menu.data_ready"
                                and type(tick) is int and tick > 0 and tick not in menu_ticks
                                and tick == data["hook_tick_ms"] and type(frame["epoch"]) is int
                                and frame["epoch"] > 0 and frame["epoch"] == data["epoch"]
                                and duration(frame["e2e_ms"]) == duration(elapsed), "invalid Tab pair")
                        menu_ticks.add(tick)
                        ready.append(duration(data["data_ready_ms"]))
                    result["tab_present_ms"] = stats(tab)
                    result["tab_data_ready_ms"] = stats(ready)
            cases = profile["cases"]
            require(set(cases) == (BASIC if fixture == "basic-3" else FULL), "incomplete cases")
            trace = []
            for name, case in cases.items():
                samples = case["samples"]
                require(len(samples) == repeats, f"incomplete samples for {name}")
                rows = []
                for sample in samples:
                    key = sample["request"]
                    require(re.fullmatch(fr"{pid}-[0-9]+", key) and key not in requests, "invalid or duplicate request")
                    requests.add(key)
                    rows.append(phases(sample, name in PASTE))
                    trace.append({"case": name, "request": key, **rows[-1]})
                # Retain one actual slow trace. Maxima from unrelated requests cannot be added.
                slowest = max(range(repeats), key=lambda i: rows[i]["wall_ms"])
                result["cases"][name] = {
                    "timings": {k: stats(r[k] for r in rows) for k in rows[0]},
                    "slowest": {"request": samples[slowest]["request"], **rows[slowest]},
                }
            # Summarize the fixed action mix separately from each case. Link
            # long entry waits back to the precise receipt even if some other
            # operation took longer overall.
            result["mix"] = {k: stats(s[k] for s in trace) for k in
                             ("wall_ms", "native_ms", "entry_delta_ms", "pre_ms", "action_ms", "post_ms")}
            result["longest_entry"] = max(trace, key=lambda s: s["entry_delta_ms"])
            results.append(result)
    return {"run": report["run"], "package_sha256": report["package_sha256"], "psd_sha256": fixture,
            "profiles": results}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    try:
        result = summarize(json.loads(args.report.read_text("utf-8-sig")))
    except (OSError, ValueError, KeyError, TypeError, AttributeError, OverflowError) as error:
        parser.error(f"invalid benchmark report: {error}")
    print(json.dumps(result, ensure_ascii=False, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
