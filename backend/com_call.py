"""Bounded, single-use STA calls. Never pass a Photoshop proxy across threads."""
import sys
import threading
from concurrent.futures import Future
from .com_worker import IsolatedApplication


_local = threading.local()
_slots = {name: threading.Lock() for name in ('view', 'native')}


# The two apartments can bind independently. Photoshop 24 can lose the
# outer DoJavaScript return value when even a read enters the same engine.
_script_slot = threading.Lock()


def read_script(application, script):
    """Do not queue stale observations behind an interactive native edit."""
    if _slots['native'].locked() or not _script_slot.acquire(blocking=False):
        raise RuntimeError('Photoshop 正在执行脚本，已跳过本次读取')
    try:
        return application.DoJavaScript(script)
    finally:
        _script_slot.release()


def in_apartment():
    return getattr(_local, 'sta', False)


class ComCall:
    """Bind before publication. A timed-out bind can never start a script."""

    @classmethod
    def isolated(cls, channel, pid=None, timeout=2):
        return cls(channel, IsolatedApplication(channel, pid, timeout), timeout)

    def __init__(self, channel, attach, timeout=2):
        self.worker = attach if isinstance(attach, IsolatedApplication) else None
        # ROT binding itself may wait for the active JSX to finish. Discard
        # a speculative view lookup before creating its apartment in that case.
        if channel == 'view' and _slots['native'].locked():
            raise RuntimeError('Photoshop 正在执行原生脚本，已跳过本次视图连接')
        self._slot = _slots[channel]
        self._command = Future()
        self._result = Future()
        ready = Future()
        if not self._slot.acquire(blocking=False):
            raise RuntimeError('上次 Photoshop COM 调用尚未退出，未开始新的调用')
        thread = threading.Thread(target=self._worker, args=(attach, ready),
                                  name='photoshop-sta-'+channel, daemon=True)
        try:
            thread.start()
        except BaseException:
            self._slot.release()
            raise
        try:
            ready.result(timeout)
        except BaseException:
            self.close()
            raise

    def _worker(self, attach, ready):
        app = result = error = None
        initialized = reserved = False
        try:
            if self.worker is None and sys.platform == 'win32':
                import pythoncom
                pythoncom.CoInitializeEx(pythoncom.COINIT_APARTMENTTHREADED)
                initialized = True
            _local.sta = self.worker is None
            app = attach()
            if self._slot is _slots['native']:
                # Reserve before reporting ready, hence before publishing a
                # write. Never dispatch after a failed or timed-out bind.
                reserved = _script_slot.acquire(timeout=.25)
                if not reserved:
                    raise RuntimeError('Photoshop 上次脚本读取尚未退出，未提交修改')
            ready.set_result(None)
            command = self._command.result()
            if command is not None:
                result = command(app)
        except BaseException as exc:
            error = exc.with_traceback(None)
        finally:
            app = None
            try:
                if self.worker is not None:
                    self.worker.close()
                if initialized:
                    pythoncom.CoUninitialize()
            finally:
                if reserved:
                    _script_slot.release()
                self._slot.release()
        if error is not None:
            (self._result if ready.done() else ready).set_exception(error)
        else:
            self._result.set_result(result)

    def submit(self, command):
        self._command.set_result(command)
        return self._result

    def close(self):
        # Release a preflight reservation only. Never cancel an in-flight write.
        if not self._command.done():
            self._command.set_result(None)


class BoundScript:
    def __init__(self, call, invoke):
        self.call = call
        self.invoke = invoke

    def start(self, folder, request, ready, record):
        return self.call.submit(lambda app: record(self.invoke(app, folder, request, ready)))

    def __call__(self, folder, request, ready):
        return self.start(folder, request, ready, lambda value: value).result()
