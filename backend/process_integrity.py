"""Read-only Windows process integrity level and hook-event ring storage."""
import ctypes
from ctypes import wintypes as W
import json
import os
from pathlib import Path
import subprocess
import threading
import time

INTEGRITY_NAMES = (
    (0x0000, 'untrusted'),
    (0x1000, 'low'),
    (0x2000, 'medium'),
    (0x2100, 'medium-plus'),
    (0x3000, 'high'),
    (0x4000, 'system'),
)


def integrity_name(rid):
    if not isinstance(rid, int) or rid < 0:
        return 'unknown'
    chosen = 'untrusted'
    for threshold, name in INTEGRITY_NAMES:
        if rid >= threshold:
            chosen = name
    return chosen


def photoshop_identity(pid):
    """Verify a previously discovered Photoshop PID without retaining a handle."""
    if os.name!='nt' or not pid:return None
    import win32api,win32event,win32process
    from pywintypes import error as WindowsError
    try:
        process=win32api.OpenProcess(0x1000|0x100000,False,pid)  # limited query and synchronize
        try:
            if win32event.WaitForSingleObject(process,0)!=win32event.WAIT_TIMEOUT:return None
            if Path(win32process.GetModuleFileNameEx(process,0)).name.lower()!='photoshop.exe':return None
            return pid,int(win32process.GetProcessTimes(process)['CreationTime'].timestamp()*1000)
        finally:
            process.Close()
    except (OSError,ValueError,RuntimeError,WindowsError):
        return None


def process_integrity(pid):
    """Return {'pid', 'rid', 'level'} for a running Windows process, read-only."""
    if os.name != 'nt' or not isinstance(pid, int) or pid <= 0:
        return {'pid': pid, 'rid': None, 'level': 'unknown'}
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    advapi = ctypes.WinDLL('advapi32', use_last_error=True)
    kernel.OpenProcess.argtypes = (W.DWORD, W.BOOL, W.DWORD)
    kernel.OpenProcess.restype = W.HANDLE
    kernel.CloseHandle.argtypes = (W.HANDLE,)
    advapi.OpenProcessToken.argtypes = (W.HANDLE, W.DWORD, ctypes.POINTER(W.HANDLE))
    advapi.GetTokenInformation.argtypes = (
        W.HANDLE, ctypes.c_int, ctypes.c_void_p, W.DWORD, ctypes.POINTER(W.DWORD),
    )
    advapi.GetSidSubAuthorityCount.argtypes = (ctypes.c_void_p,)
    advapi.GetSidSubAuthorityCount.restype = ctypes.POINTER(ctypes.c_ubyte)
    advapi.GetSidSubAuthority.argtypes = (ctypes.c_void_p, W.DWORD)
    advapi.GetSidSubAuthority.restype = ctypes.POINTER(W.DWORD)

    process = kernel.OpenProcess(0x1000, False, pid)
    if not process:
        error = ctypes.get_last_error()
        return {'pid': pid, 'rid': None, 'level': 'access-denied' if error == 5 else 'unknown', 'error': error}
    token = W.HANDLE()
    try:
        if not advapi.OpenProcessToken(process, 8, ctypes.byref(token)):
            error = ctypes.get_last_error()
            return {'pid': pid, 'rid': None, 'level': 'access-denied' if error == 5 else 'unknown', 'error': error}
        length = W.DWORD(0)
        advapi.GetTokenInformation(token, 25, None, 0, ctypes.byref(length))
        if not length.value:
            return {'pid': pid, 'rid': None, 'level': 'unknown'}
        buf = ctypes.create_string_buffer(length.value)
        if not advapi.GetTokenInformation(token, 25, buf, length, ctypes.byref(length)):
            return {'pid': pid, 'rid': None, 'level': 'unknown'}
        sid = ctypes.cast(buf, ctypes.POINTER(ctypes.c_void_p))[0]
        count = advapi.GetSidSubAuthorityCount(sid).contents.value
        if not count:
            return {'pid': pid, 'rid': None, 'level': 'unknown'}
        rid = int(advapi.GetSidSubAuthority(sid, count - 1).contents.value)
        return {'pid': pid, 'rid': rid, 'level': integrity_name(rid)}
    finally:
        if token:
            kernel.CloseHandle(token)
        kernel.CloseHandle(process)


def compare_integrity(hotkey_info, photoshop_infos):
    """Evaluate UIPI compatibility between HotkeyHost and Photoshop processes."""
    hotkey_rid = (hotkey_info or {}).get('rid')
    mismatched = False
    elevated_ps = False
    for ps in photoshop_infos or ():
        ps_rid = (ps or {}).get('rid')
        ps_level = (ps or {}).get('level')
        if ps_level == 'access-denied':
            elevated_ps = True
            mismatched = True
        elif isinstance(hotkey_rid, int) and isinstance(ps_rid, int) and hotkey_rid < ps_rid:
            mismatched = True
            if ps_rid >= 0x3000:
                elevated_ps = True
    message = ''
    if mismatched:
        if elevated_ps:
            message = 'Photoshop 正在以管理员或更高权限运行，按键会被 Windows 拦截；请以普通权限重启 Photoshop'
        else:
            message = '快捷键程序权限低于 Photoshop，按键会被 Windows 拦截；请通过桌面重新启动后台'
    return {
        'ok': not mismatched,
        'mismatch': mismatched,
        'elevated_photoshop': elevated_ps,
        'message': message,
    }


def parent_process_info(pid=None):
    """Return {'pid', 'name'} for the parent of pid (default current process), read-only."""
    target_pid = os.getpid() if pid is None else pid
    if os.name != 'nt' or not isinstance(target_pid, int) or target_pid <= 0:
        return {'pid': None, 'name': ''}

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
    kernel.CloseHandle.argtypes = (W.HANDLE,)

    snap = kernel.CreateToolhelp32Snapshot(0x00000002, 0)
    if not snap or snap == W.HANDLE(-1).value:
        return {'pid': None, 'name': ''}
    try:
        names = {}
        parent_pid = None
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
        ok = kernel.Process32FirstW(snap, ctypes.byref(entry))
        while ok:
            names[int(entry.th32ProcessID)] = str(entry.szExeFile)
            if int(entry.th32ProcessID) == target_pid:
                parent_pid = int(entry.th32ParentProcessID)
            ok = kernel.Process32NextW(snap, ctypes.byref(entry))
        return {'pid': parent_pid, 'name': names.get(parent_pid, '') if parent_pid else ''}
    finally:
        kernel.CloseHandle(snap)


def launch_via_desktop_explorer(exe_path, arguments='', workdir=None):
    """Launch a verified executable through Desktop Explorer's ShellExecute (non-elevated Medium IL)."""
    if os.name != 'nt':
        return False
    exe = Path(exe_path).resolve()
    if not exe.is_file():
        return False
    cwd = Path(workdir).resolve() if workdir else exe.parent
    def ps_quote(value):
        return "'" + str(value).replace("'", "''") + "'"
    script = (
        "$shell = New-Object -ComObject Shell.Application; "
        "$desktop = $shell.Windows().FindWindowSW(0, 0, 8, 0, 1); "
        "if (-not $desktop) { exit 2 }; "
        f"$desktop.Document.Application.ShellExecute({ps_quote(exe)}, {ps_quote(arguments)}, {ps_quote(cwd)}, 'open', 1)"
    )
    try:
        res = subprocess.run(
            ['powershell.exe', '-NoProfile', '-STA', '-NonInteractive', '-Command', script],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=10,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        return res.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def collect_integrity_report(backend_pid=None, hotkey_pid=None, menu_pid=None, photoshop_pids=(), reader=process_integrity):
    """Collect integrity levels for backend, HotkeyHost, MenuHost, and Photoshop."""
    backend_info = reader(backend_pid) if backend_pid else None
    hotkey_info = reader(hotkey_pid) if hotkey_pid else None
    menu_info = reader(menu_pid) if menu_pid else None
    ps_infos = [reader(pid) for pid in photoshop_pids if pid]
    verdict = compare_integrity(hotkey_info, ps_infos)
    return {
        **verdict,
        'backend': backend_info,
        'backend_parent': parent_process_info(backend_pid) if backend_pid else None,
        'hotkey': hotkey_info,
        'menu': menu_info,
        'photoshop': ps_infos,
        'checked_at_ms': round(time.time() * 1000),
    }


class HookEventLog:
    """Bounded persistent JSONL ring buffer for keyboard hook anomalies."""

    def __init__(self, path, max_events=500):
        self.path = Path(path)
        self.max_events = max(10, int(max_events))
        self.lock = threading.Lock()
        self._recent = []
        self._load_existing()

    def _load_existing(self):
        try:
            if not self.path.is_file():
                return
            lines = self.path.read_text(encoding='utf-8', errors='replace').splitlines()
            items = []
            for line in lines[-self.max_events:]:
                try:
                    row = json.loads(line)
                    if isinstance(row, dict):
                        items.append(row)
                except ValueError:
                    continue
            self._recent = items[-self.max_events:]
        except OSError:
            self._recent = []

    def append(self, event_type, **fields):
        row = {'type': str(event_type), 'time_ms': round(time.time() * 1000), **fields}
        encoded = json.dumps(row, ensure_ascii=False, separators=(',', ':'))
        with self.lock:
            self._recent.append(row)
            if len(self._recent) > self.max_events:
                self._recent = self._recent[-self.max_events:]
            try:
                self.path.parent.mkdir(parents=True, exist_ok=True)
                with self.path.open('a', encoding='utf-8') as handle:
                    handle.write(encoded + '\n')
                if self.path.stat().st_size > self.max_events * 320:
                    tmp = self.path.with_suffix('.jsonl.tmp')
                    tmp.write_text(
                        '\n'.join(json.dumps(item, ensure_ascii=False, separators=(',', ':')) for item in self._recent) + '\n',
                        encoding='utf-8',
                    )
                    os.replace(tmp, self.path)
            except OSError:
                pass
        return row

    def recent(self, limit=30):
        with self.lock:
            return list(self._recent[-limit:])
