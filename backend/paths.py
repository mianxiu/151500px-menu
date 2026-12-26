"""Read-only application resources and writable per-user application data."""
import os
from contextlib import contextmanager
from functools import lru_cache
from pathlib import Path
import sys
import threading


def resource_root():
    if getattr(sys, "frozen", False):
        return Path(sys._MEIPASS)
    return Path(__file__).resolve().parents[1]


ROOT = resource_root()
_dll_directory_lock = threading.Lock()


@contextmanager
def system_dll_search():
    """Temporarily restore system DLL lookup while creating an external process."""
    if not getattr(sys, 'frozen', False):
        yield
        return
    import ctypes
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.GetDllDirectoryW.argtypes = [ctypes.c_uint, ctypes.c_wchar_p]
    kernel.SetDllDirectoryW.argtypes = [ctypes.c_wchar_p]
    with _dll_directory_lock:
        previous = ctypes.create_unicode_buffer(32768)
        ctypes.set_last_error(0)
        size = kernel.GetDllDirectoryW(len(previous), previous)
        if size >= len(previous) or (not size and ctypes.get_last_error()):
            raise ctypes.WinError(ctypes.get_last_error())
        if not kernel.SetDllDirectoryW(None):
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            yield
        finally:
            if not kernel.SetDllDirectoryW(previous.value or None):
                raise ctypes.WinError(ctypes.get_last_error())


def file_stamp(path):
    stat = path.stat()
    return stat.st_mtime_ns, stat.st_size, stat.st_ino


@lru_cache(maxsize=8)
def _jsx_source(path, stamp):
    return path.read_text('utf-8')


def jsx_source(path):
    return _jsx_source(path, file_stamp(path))


def application_data_root(local):
    local = Path(local)
    legacy = local / 'PhotoshopMenu'
    # Existing installations retain their complete state, including unknown requests.
    return legacy if legacy.exists() else local / '151500px-menu'


def runtime_dir():
    if getattr(sys, "frozen", False):
        executable=Path(sys.executable).resolve()
        # Bind an installed entry to its own data even when launched from a
        # packaged desktop host whose AppData writes are Windows-redirected.
        if executable.parent.name.lower()=='app' and executable.parent.parent.name in ('PhotoshopMenu', '151500px-menu'):
            return executable.parent.parent
        return application_data_root(os.environ.get("LOCALAPPDATA", str(Path.home() / "AppData/Local")))
    return ROOT / ".runtime"


def is_unified_host():
    if not getattr(sys, "frozen", False):
        return False
    root = resource_root()
    return (root / 'native/HotkeyHost.dll').is_file() and (root / 'native/MenuHost.dll').is_file()


def hotkey_host_present():
    root = resource_root()
    if getattr(sys, "frozen", False) and (root / 'native/HotkeyHost.dll').is_file():
        return True
    return (root / 'native/HotkeyHost.exe').is_file()


def menu_host_present():
    root = resource_root()
    if getattr(sys, "frozen", False) and (root / 'native/MenuHost.dll').is_file():
        return True
    return (root / 'native/MenuHost.exe').is_file()


def hotkey_host_command(*args):
    root = resource_root()
    if getattr(sys, "frozen", False) and (root / 'native/HotkeyHost.dll').is_file():
        return [str(Path(sys.executable).resolve()), '--hotkey-host', *(str(a) for a in args)]
    return [str(root / 'native/HotkeyHost.exe'), *(str(a) for a in args)]


def menu_host_command(*args):
    root = resource_root()
    if getattr(sys, "frozen", False) and (root / 'native/MenuHost.dll').is_file():
        return [str(Path(sys.executable).resolve()), '--menu-host', *(str(a) for a in args)]
    return [str(root / 'native/MenuHost.exe'), *(str(a) for a in args)]


def overlay_command(url, token, runtime):
    root = resource_root()
    return menu_host_command(
        '--parent', str(os.getpid()),
        '--paint-history', str(Path(runtime) / 'paint-history.json'),
        '--icon', str(root / 'frontend/public/icon.ico'),
    )
