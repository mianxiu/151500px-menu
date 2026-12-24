"""Clean backend restart helpers: bounded transient IPC cleanup, owned-helper
teardown, and parent-PID exit handoff without touching user settings or unknown writes."""
import ctypes
from ctypes import wintypes as W
import json
import logging
import os
from pathlib import Path
import shutil
import time


TRANSIENT_UXP_READ_FILES = (
    'menu-context-request.json',
    'menu-context-cancel.json',
    'menu-context-result.json',
    'layer-search-request.json',
    'layer-search-result.json',
    'input-tool-request.json',
    'input-tool-response.json',
)

OWNED_HELPER_NAMES = frozenset(('menuhost.exe', 'hotkeyhost.exe', 'controlhost.exe'))
APP_EXECUTABLE_NAMES = frozenset(('151500px-menu.exe', 'photoshopmenu.exe'))


def _unlink_quiet(path):
    try:
        path.unlink()
        return True
    except FileNotFoundError:
        return False
    except OSError:
        logging.debug('Skipped locked transient file during clean restart: %s', path)
        return False


def _is_stale_probe_request(path, now_ms):
    try:
        raw = path.read_text('utf-8-sig')
        if len(raw) > 65536:
            return False
        data = json.loads(raw)
    except (OSError, ValueError):
        return True
    if not isinstance(data, dict):
        return True
    modifying = data.get('operation') in ('set_label', 'new_document')
    if not modifying:
        return True
    expires = data.get('expires_at_ms')
    return isinstance(expires, (int, float)) and expires < now_ms


def cleanup_transient_state(runtime, uxp_storage=None, *, has_pending_write=False, now_ms=None):
    """Remove stale transient IPC/staging files while preserving settings, logs,
    paint history, backups, and any active or unknown Photoshop write receipts."""
    runtime = Path(runtime)
    now_ms = int(time.time() * 1000) if now_ms is None else now_ms
    removed_files = 0
    removed_dirs = 0

    if runtime.is_dir():
        for item in runtime.glob('*.tmp'):
            if item.is_file() and _unlink_quiet(item):
                removed_files += 1
        staging = runtime / 'uxp-management' / 'staging'
        if staging.is_dir():
            for child in list(staging.iterdir()):
                try:
                    if child.is_dir() and not child.is_symlink():
                        shutil.rmtree(child)
                        removed_dirs += 1
                    elif child.is_file():
                        child.unlink()
                        removed_files += 1
                except OSError:
                    logging.debug('Skipped staging entry during clean restart: %s', child)

    storage = Path(uxp_storage) if uxp_storage is not None else (
        Path(os.environ.get('APPDATA', str(Path.home() / 'AppData/Roaming'))) / 'Adobe/UXP/PluginsStorage/PHSP'
    )
    if storage.is_dir():
        for folder in storage.glob('*/External/com.15100px.menu.offline-probe/PluginData'):
            if not folder.is_dir():
                continue
            for name in TRANSIENT_UXP_READ_FILES:
                if _unlink_quiet(folder / name):
                    removed_files += 1
            if not has_pending_write:
                req = folder / 'probe-request.json'
                req_present = req.exists()
                req_cleared = not req_present
                if req_present and _is_stale_probe_request(req, now_ms):
                    req_cleared = _unlink_quiet(req)
                    if req_cleared:
                        removed_files += 1
                if req_cleared and _unlink_quiet(folder / 'probe-response.json'):
                    removed_files += 1
                for tmp in folder.glob('*.tmp'):
                    if tmp.is_file() and _unlink_quiet(tmp):
                        removed_files += 1

    return {
        'removed_files': removed_files,
        'removed_dirs': removed_dirs,
        'preserved_pending': bool(has_pending_write),
    }


def _find_app_process_pids(app_dir, *, exclude_pids=(), allowed_names=OWNED_HELPER_NAMES):
    """Return PIDs of live processes whose executable resides strictly inside app_dir."""
    if os.name != 'nt' or not app_dir:
        return []
    root = Path(app_dir).resolve()
    excluded = {os.getpid(), *(int(p) for p in exclude_pids if p)}
    names = frozenset(n.lower() for n in allowed_names)

    class PROCESSENTRY32W(ctypes.Structure):
        _fields_ = [
            ('dwSize', W.DWORD),
            ('cntUsage', W.DWORD),
            ('th32ProcessID', W.DWORD),
            ('th32DefaultHeapID', ctypes.c_size_t),
            ('th32ModuleID', W.DWORD),
            ('cntThreads', W.DWORD),
            ('th32ParentProcessID', W.DWORD),
            ('pcPriClassBase', ctypes.c_long),
            ('dwFlags', W.DWORD),
            ('szExeFile', W.WCHAR * 260),
        ]

    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateToolhelp32Snapshot.argtypes = (W.DWORD, W.DWORD)
    kernel.CreateToolhelp32Snapshot.restype = W.HANDLE
    kernel.Process32FirstW.argtypes = (W.HANDLE, ctypes.POINTER(PROCESSENTRY32W))
    kernel.Process32FirstW.restype = W.BOOL
    kernel.Process32NextW.argtypes = (W.HANDLE, ctypes.POINTER(PROCESSENTRY32W))
    kernel.Process32NextW.restype = W.BOOL
    kernel.OpenProcess.argtypes = (W.DWORD, W.BOOL, W.DWORD)
    kernel.OpenProcess.restype = W.HANDLE
    kernel.QueryFullProcessImageNameW.argtypes = (W.HANDLE, W.DWORD, W.LPWSTR, ctypes.POINTER(W.DWORD))
    kernel.QueryFullProcessImageNameW.restype = W.BOOL
    kernel.CloseHandle.argtypes = (W.HANDLE,)

    snap = kernel.CreateToolhelp32Snapshot(0x00000002, 0)
    if not snap or snap == W.HANDLE(-1).value:
        return []
    candidates = []
    try:
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(entry)
        ok = kernel.Process32FirstW(snap, ctypes.byref(entry))
        while ok:
            pid = int(entry.th32ProcessID)
            if pid not in excluded and entry.szExeFile.lower() in names:
                candidates.append(pid)
            ok = kernel.Process32NextW(snap, ctypes.byref(entry))
    finally:
        kernel.CloseHandle(snap)

    matched = []
    for pid in candidates:
        handle = kernel.OpenProcess(0x1000, False, pid)
        if not handle:
            continue
        try:
            buf = ctypes.create_unicode_buffer(1024)
            size = W.DWORD(len(buf))
            if not kernel.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size)):
                continue
            exe_path = Path(buf.value).resolve()
            if exe_path.name.lower() not in names:
                continue
            try:
                exe_path.relative_to(root)
            except ValueError:
                continue
            matched.append(pid)
        except OSError:
            continue
        finally:
            kernel.CloseHandle(handle)
    return matched


def wait_for_app_processes(app_dir, *, exclude_pids=(), timeout=3.0, include_exe_names=()):
    """Wait briefly for child helpers/workers inside app_dir to exit on their own."""
    allowed = OWNED_HELPER_NAMES | frozenset(n.lower() for n in include_exe_names)
    deadline = time.monotonic() + max(0.0, float(timeout))
    remaining = _find_app_process_pids(app_dir, exclude_pids=exclude_pids, allowed_names=allowed)
    while remaining and time.monotonic() < deadline:
        time.sleep(0.1)
        remaining = _find_app_process_pids(app_dir, exclude_pids=exclude_pids, allowed_names=allowed)
    return remaining


def terminate_lingering_app_helpers(app_dir, *, exclude_pids=(), wait_seconds=1.5, include_exe_names=()):
    """Terminate only verified lingering helper/worker processes whose executable
    resides strictly inside app_dir."""
    if os.name != 'nt' or not app_dir:
        return []
    root = Path(app_dir).resolve()
    allowed = OWNED_HELPER_NAMES | frozenset(n.lower() for n in include_exe_names)
    candidates = _find_app_process_pids(root, exclude_pids=exclude_pids, allowed_names=allowed)
    if not candidates:
        return []

    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = (W.DWORD, W.BOOL, W.DWORD)
    kernel.OpenProcess.restype = W.HANDLE
    kernel.QueryFullProcessImageNameW.argtypes = (W.HANDLE, W.DWORD, W.LPWSTR, ctypes.POINTER(W.DWORD))
    kernel.QueryFullProcessImageNameW.restype = W.BOOL
    kernel.TerminateProcess.argtypes = (W.HANDLE, W.UINT)
    kernel.TerminateProcess.restype = W.BOOL
    kernel.WaitForSingleObject.argtypes = (W.HANDLE, W.DWORD)
    kernel.WaitForSingleObject.restype = W.DWORD
    kernel.CloseHandle.argtypes = (W.HANDLE,)

    terminated = []
    # PROCESS_TERMINATE (0x0001) | SYNCHRONIZE (0x00100000) | PROCESS_QUERY_LIMITED_INFORMATION (0x1000)
    access = 0x0001 | 0x00100000 | 0x1000
    wait_ms = max(100, int(wait_seconds * 1000))
    for pid in candidates:
        handle = kernel.OpenProcess(access, False, pid)
        if not handle:
            continue
        try:
            buf = ctypes.create_unicode_buffer(1024)
            size = W.DWORD(len(buf))
            if not kernel.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size)):
                continue
            exe_path = Path(buf.value).resolve()
            if exe_path.name.lower() not in allowed:
                continue
            try:
                exe_path.relative_to(root)
            except ValueError:
                continue
            if kernel.TerminateProcess(handle, 0):
                kernel.WaitForSingleObject(handle, wait_ms)
                terminated.append(pid)
        except OSError:
            continue
        finally:
            kernel.CloseHandle(handle)
    return terminated


def wait_for_pid_exit(pid, timeout=6.0):
    """Wait until the previous backend process has completely exited before
    opening log files or binding the local HTTP port."""
    if not isinstance(pid, int) or pid <= 0 or pid == os.getpid():
        return True
    if os.name != 'nt':
        deadline = time.monotonic() + max(0.0, float(timeout))
        while time.monotonic() < deadline:
            try:
                os.kill(pid, 0)
            except OSError:
                return True
            time.sleep(0.05)
        return False
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = (W.DWORD, W.BOOL, W.DWORD)
    kernel.OpenProcess.restype = W.HANDLE
    kernel.WaitForSingleObject.argtypes = (W.HANDLE, W.DWORD)
    kernel.WaitForSingleObject.restype = W.DWORD
    kernel.CloseHandle.argtypes = (W.HANDLE,)
    # SYNCHRONIZE = 0x00100000
    handle = kernel.OpenProcess(0x00100000, False, pid)
    if not handle:
        return True
    try:
        result = kernel.WaitForSingleObject(handle, max(0, int(timeout * 1000)))
        return result == 0  # WAIT_OBJECT_0
    finally:
        kernel.CloseHandle(handle)
