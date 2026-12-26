"""Independent native Windows management window."""
import os
from pathlib import Path
import subprocess
import threading
import time
import webbrowser

from .paths import ROOT, menu_host_command, menu_host_present, runtime_dir, system_dll_search


TITLE = "151500px-menu — 后台管理"


class ControlWindow:
    def __init__(self, url, runtime=None, manager=None):
        self.url = url
        self.runtime = Path(runtime) if runtime else runtime_dir()
        self.hwnd = None
        self.process = None
        self.manager = manager
        self.stopping = threading.Event()
        # Async dispatch can be cancelled while its open worker is still
        # running. Shutdown also runs in a worker.
        self._lifecycle = threading.Lock()

    def _owns(self, hwnd):
        import pywintypes
        import win32gui
        import win32process

        process = self.process
        if not hwnd or process is None or process.poll() is not None:
            return False
        try:
            return (win32gui.IsWindow(hwnd) and win32gui.GetWindowText(hwnd) == TITLE
                    and win32process.GetWindowThreadProcessId(hwnd)[1] == process.pid
                    and process.poll() is None)
        except (OSError, pywintypes.error):
            return False

    def _find_window(self):
        import win32gui
        found = []

        def candidate(hwnd, unused):
            if self._owns(hwnd):
                found.append(hwnd)

        win32gui.EnumWindows(candidate, None)
        return found[0] if len(found) == 1 else None

    def _require_running_application(self):
        application = getattr(self.manager, "application", None)
        if getattr(application, "closing", False) is True or getattr(application, "updating", False) is True:
            raise RuntimeError("后台正在关闭或更新，请稍后重试")

    def open_updates(self, loop=None):
        if os.name != "nt" or os.environ.get("PX_MENU_NATIVE_MANAGER_TRIAL", "1") == "0":
            self._require_running_application()
            webbrowser.open(self.url + "/#maintenance/updates")
            return {"message": "已打开应用更新页面"}
        return self.open(loop, updates=True)

    def open(self, loop=None, *, updates=False):
        with self._lifecycle:
            self._require_running_application()
            if os.name != "nt":
                webbrowser.open(self.url)
                return {"message": "后台管理已在浏览器打开"}
            import win32gui
            if self.process is not None and self.process.poll() is None and self.stopping.is_set():
                raise RuntimeError("后台管理窗口正在关闭，请稍后重试")
            if not self._owns(self.hwnd):
                self.hwnd = None
                if self.process is None or self.process.poll() is not None:
                    self._launch(loop)
                deadline = time.monotonic() + 12
                while time.monotonic() < deadline and self.process.poll() is None:
                    self._require_running_application()
                    self.hwnd = self._find_window()
                    if self.hwnd:
                        break
                    time.sleep(.015)
            # Recheck ownership after enumeration and again after restoring.
            self._require_running_application()
            hwnd = self.hwnd
            if not self._owns(hwnd):
                self.hwnd = None
                raise RuntimeError(f"后台窗口未就绪，可手动访问 {self.url}")
            if updates:
                if win32gui.GetClassName(hwnd) != "151500pxMenuManagerImGui":
                    raise RuntimeError("无法确认后台管理窗口")
                win32gui.PostMessage(hwnd, 0x8081, 0, 0)  # WM_APP + 129, navigation only
            win32gui.ShowWindow(hwnd, 9)
            try:
                if self._owns(hwnd):
                    win32gui.SetForegroundWindow(hwnd)
            except Exception:
                pass
            return {"message": "后台管理已打开"}

    def _launch(self, loop):
        native = os.environ.get("PX_MENU_NATIVE_MANAGER_TRIAL", "1") != "0"
        if native:
            if not menu_host_present():
                raise RuntimeError(f"后台窗口组件缺失，可手动访问 {self.url}")
            if self.manager is None or loop is None:
                raise RuntimeError(f"后台窗口连接未就绪，可手动访问 {self.url}")
            command = menu_host_command(
                "--manager-window", "--parent", str(os.getpid()),
                "--icon", str(ROOT / "frontend/public/icon.ico"),
            )
            streams = subprocess.PIPE
        else:
            host = ROOT / "native/control/ControlHost.exe"
            if not host.is_file():
                raise RuntimeError(f"后台窗口组件缺失，可手动访问 {self.url}")
            command = [str(host), self.url, str(os.getpid())]
            streams = subprocess.DEVNULL
        stopping = threading.Event()
        with system_dll_search():
            process = subprocess.Popen(
                command, stdin=streams, stdout=streams, stderr=subprocess.DEVNULL,
                creationflags=subprocess.CREATE_NO_WINDOW,
            )
        self.process, self.stopping = process, stopping
        if native:
            threading.Thread(target=self.manager.serve, args=(process, loop, stopping),
                             daemon=True, name="native-manager").start()

    def close(self, force=False):
        with self._lifecycle:
            process = self.process
            if process is None:
                return
            if process.poll() is not None:
                self.stopping.set()
                self.hwnd = None
                return
            hwnd = self.hwnd or self._find_window()
            if not self._owns(hwnd):
                if force:
                    self.stopping.set()
                    for stream in (getattr(process, 'stdin', None), getattr(process, 'stdout', None)):
                        if stream is not None:
                            try:
                                stream.close()
                            except OSError:
                                pass
                    terminate = getattr(process, 'terminate', None)
                    if terminate is not None:
                        try:
                            terminate()
                            process.wait(timeout=2)
                        except (OSError, subprocess.TimeoutExpired):
                            pass
                    self.hwnd = None
                return
            import win32gui

            if not self.stopping.is_set():
                self.stopping.set()
                win32gui.PostMessage(hwnd, 0x0010, 0, 0)
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                if not force:
                    return
                for stream in (getattr(process, 'stdin', None), getattr(process, 'stdout', None)):
                    if stream is not None:
                        try:
                            stream.close()
                        except OSError:
                            pass
                terminate = getattr(process, 'terminate', None)
                if terminate is not None:
                    try:
                        terminate()
                        process.wait(timeout=2)
                    except (OSError, subprocess.TimeoutExpired):
                        pass
            self.hwnd = None
