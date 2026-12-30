"""Measure allocation and latency of Windows polling, without a Photoshop session.

Run in a fresh interpreter with python -m tools.windows_poll_bench. The focus
probe supplies a nonexistent thread and never reads the user's focused window.
"""
import ctypes
import gc
import json
import os
import statistics
import time
import tracemalloc
from unittest.mock import patch

import win32api
import win32process

from backend.desktop import process_parent
from backend.panel_context import PanelContext
from backend.process_integrity import parent_process_info
from backend.version import APP_VERSION


def private_bytes():
    return win32process.GetProcessMemoryInfo(win32api.GetCurrentProcess())['PagefileUsage']


def measure(label, read, count):
    read()
    gc.collect()
    times = []
    before = private_bytes()
    tracemalloc.start()
    try:
        baseline = tracemalloc.get_traced_memory()[0]
        pointers = len(ctypes._pointer_type_cache)
        for _ in range(count):
            read()
        gc.collect()
        after = private_bytes()
        retained = tracemalloc.get_traced_memory()[0] - baseline
    finally:
        tracemalloc.stop()
    growth = len(ctypes._pointer_type_cache) - pointers
    # Keep the timing samples and tracing overhead out of each other's pass.
    for _ in range(count):
        start = time.perf_counter_ns()
        read()
        times.append(time.perf_counter_ns() - start)
    return dict(version=APP_VERSION, label=label, n=count, private=after-before, py=retained,
                pointers=growth, median_ns=statistics.median(times),
                p95_ns=sorted(times)[(count*95-1)//100], max_ns=max(times), raw_ns=times)


def main():
    if not hasattr(ctypes, '_pointer_type_cache'):
        raise RuntimeError('This benchmark requires the project CPython ctypes pointer cache')
    panel = PanelContext(None)
    with patch.object(win32process, 'GetWindowThreadProcessId', lambda hwnd: (0xfffffffe, os.getpid())):
        print(json.dumps(measure('focus_no_window', lambda: panel.focus_window(0), 4000)))
    print(json.dumps(measure('parent', parent_process_info, 100)))
    print(json.dumps(measure('parent_desktop', lambda: process_parent(os.getpid()), 100)))


if __name__ == '__main__':
    main()
