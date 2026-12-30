"""High-precision UTC wall clock for comparing against UXP Date.now() timestamps.

On Windows, Python's time.time() and time.time_ns() call GetSystemTimeAsFileTime(),
which advances in coarse 15.625 ms ticks under default system timer resolution.
Photoshop UXP's Date.now() uses sub-millisecond wall time, so a freshly written
snapshot can appear ahead of Python's coarse clock and fail 0 <= age checks.
"""
import ctypes
import sys
import time

_REAL_TIME = time.time
_REAL_TIME_NS = time.time_ns
_WINDOWS_EPOCH_OFFSET_100NS = 116444736000000000
_PRECISE_FILETIME = None

if sys.platform == 'win32':
    try:
        _fn = ctypes.WinDLL('kernel32', use_last_error=False).GetSystemTimePreciseAsFileTime
        _fn.argtypes = [ctypes.POINTER(ctypes.c_uint64)]
        _fn.restype = None
        _probe = ctypes.c_uint64(0)
        _fn(ctypes.byref(_probe))
        if _probe.value > _WINDOWS_EPOCH_OFFSET_100NS:
            _PRECISE_FILETIME = _fn
    except (AttributeError, OSError):
        _PRECISE_FILETIME = None


def _precise_filetime_100ns():
    value = ctypes.c_uint64(0)
    _PRECISE_FILETIME(ctypes.byref(value))
    return value.value - _WINDOWS_EPOCH_OFFSET_100NS


def wall_time_ms(clock=None):
    """Return current UTC epoch time in milliseconds with sub-ms precision on Windows.

    Respects patched module-level time.time functions passed via `clock` in unit tests.
    """
    if clock is not None:
        if clock is not _REAL_TIME:
            return clock() * 1000.0
    elif time.time is not _REAL_TIME:
        return time.time() * 1000.0
    if _PRECISE_FILETIME is not None:
        return _precise_filetime_100ns() / 10000.0
    return _REAL_TIME() * 1000.0


def wall_time_ns(clock=None):
    """Return current UTC epoch time in nanoseconds with sub-ms precision on Windows.

    Respects patched module-level time.time_ns functions passed via `clock` in unit tests.
    """
    if clock is not None:
        if clock is not _REAL_TIME_NS:
            return clock()
    elif time.time_ns is not _REAL_TIME_NS:
        return time.time_ns()
    if _PRECISE_FILETIME is not None:
        return _precise_filetime_100ns() * 100
    return _REAL_TIME_NS()
