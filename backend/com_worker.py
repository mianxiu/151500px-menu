"""Private, framed pipes for the Photoshop STA. No files or public listener."""
import json
import logging
import os
import secrets
import struct
import subprocess
import sys
import threading
import time

_MAX = 32 * 1024 * 1024
_idle = {}
_idle_at = {}
_lock = threading.Lock()


class NativeDiagnostics:
    """Presentation only. Never use these observations to release a reservation."""
    reasons = {
        'prepare': '正在等待 UXP 核对目标，尚未发送脚本',
        'running': '独立进程正在执行 Photoshop 脚本',
        'wait-return': '已请求结束，仍在等待 Photoshop 返回，未重复执行',
        'lost': 'COM 子进程连接中断，未确认 Photoshop 退出脚本，已暂停修改',
        'mismatch': 'Photoshop 返回值与本次脚本收据不符，已暂停修改',
        'disk': 'COM 已返回，保存退出回执失败，已保留原任务',
        'rejected': 'Photoshop 调用异常，无法确认脚本结果，已暂停修改',
        'verify': '已核对脚本退出，正在等待 UXP 确认修改或恢复结果',
    }

    def __init__(self, identity, worker):
        self.identity = identity
        self.worker = worker
        self.phase = 'prepare'

    def failed(self, error):
        from .legacy_preview import UnconfirmedNativeReturn
        if self.phase == 'disk':
            return
        if isinstance(error, UnconfirmedNativeReturn):
            self.phase = 'mismatch'
        elif self.worker and self.worker.status()['phase'] == 'disconnected':
            self.phase = 'lost'
        else:
            self.phase = 'rejected'

    def snapshot(self, recovery):
        if recovery.get('request_id') != self.identity:
            return None
        info = self.worker.status() if self.worker else {}
        phase = self.phase
        if phase in ('running', 'wait-return') and info.get('phase') == 'disconnected':
            phase = 'lost'
        return dict(info, reason=phase, message=self.reasons[phase])


def _send(stream, data):
    raw = json.dumps(data, ensure_ascii=True, allow_nan=False, separators=(',', ':')).encode('ascii')
    if not 0 < len(raw) <= _MAX:
        raise ValueError('Photoshop COM 消息长度超限')
    stream.write(struct.pack('<I', len(raw)))
    stream.write(raw)
    stream.flush()


def _receive(stream):
    header = stream.read(4)
    if len(header) != 4:
        raise EOFError('Photoshop COM 子进程连接已断开')
    size, = struct.unpack('<I', header)
    if not 0 < size <= _MAX:
        raise ValueError('Photoshop COM 消息长度无效')
    raw = stream.read(size)
    if len(raw) != size:
        raise EOFError('Photoshop COM 回执不完整')
    value = json.loads(raw)
    if not isinstance(value, dict):
        raise ValueError('Photoshop COM 回执格式无效')
    return value


def _serve(source, sink, bind, identify):
    # One fresh binding per transaction. Never retain a proxy between leases.
    app = host = None
    while True:
        try:
            request = _receive(source)
        except EOFError:
            return
        op = request['op']
        result = {'id': request['id'], 'op': op}
        try:
            if op == 'bind' and app is None:
                host = tuple(request['host'])
                if identify(host[0]) != host:
                    raise RuntimeError('Photoshop 进程已改变')
                app = bind(host[0])
                result['value'] = str(app.Path)
                if identify(host[0]) != host:
                    raise RuntimeError('Photoshop 进程已改变')
            elif op == 'script' and app is not None and identify(host[0]) == host:
                result['value'] = app.DoJavaScript(request['script'])
            elif op == 'release' and app is not None:
                app = host = None
                result['value'] = None
            else:
                raise RuntimeError('Photoshop 调用顺序或目标已改变')
        except Exception as exc:
            # COM exception text may contain the source or document contents.
            result = {'id': request['id'], 'op': op, 'error': type(exc).__name__,
                      'hresult': getattr(exc, 'hresult', None)}
        _send(sink, result)
        if 'error' in result:
            return


def _pipes():
    # A frozen windowed executable has no Python sys.stdin/sys.stdout.
    import ctypes as c
    import msvcrt
    from ctypes import wintypes as w
    kernel = c.WinDLL('kernel32', use_last_error=True)
    kernel.GetStdHandle.restype = w.HANDLE
    handles = []
    for index, query in ((-10, kernel.GetNamedPipeClientProcessId),
                         (-11, kernel.GetNamedPipeServerProcessId)):
        handle = kernel.GetStdHandle(index)
        peer = w.DWORD()
        if not handle or not query(w.HANDLE(handle), c.byref(peer)) or peer.value != os.getppid():
            raise RuntimeError('COM 子进程需要后台专用管道')
        handles.append(handle)
    def stream(name, handle, mode, flags):
        default = getattr(sys, name)
        if default is not None:
            return default.buffer
        return os.fdopen(msvcrt.open_osfhandle(handle, flags | os.O_BINARY), mode)
    return stream('stdin', handles[0], 'rb', os.O_RDONLY), stream('stdout', handles[1], 'wb', os.O_WRONLY)


def cli():
    if sys.platform != 'win32' or len(sys.argv) != 1:
        return
    try:
        source, sink = _pipes()
        import pythoncom
        import win32com.client
        from .photoshop_com_default import running_application
        from .process_integrity import photoshop_identity
        pythoncom.CoInitializeEx(pythoncom.COINIT_APARTMENTTHREADED)
        try:
            _serve(source, sink, lambda pid: running_application(win32com.client.GetActiveObject, pid),
                   photoshop_identity)
        finally:
            pythoncom.CoUninitialize()
    except Exception:
        # The parent treats a closed pipe as unconfirmed, never as success.
        sys.exit(1)


def _launch():
    command = [sys.executable]
    if not getattr(sys, 'frozen', False):
        from .paths import ROOT
        command += ['-B', str(ROOT/'main.py')]
    command.append('--photoshop-com-worker')
    if os.name == 'nt' and not getattr(sys, 'frozen', False) and sys.prefix != sys.base_prefix:
        # The Windows venv launcher forks another interpreter. Keep the
        # actual pipe owner as our direct child, just as in the frozen build.
        command = [sys._base_executable, '-B', '-c',
                   'import site,sys;sys.path.insert(0,sys.argv.pop(1));site.addsitedir(sys.argv.pop(1));'
                   'from backend.com_worker import cli;cli()', str(ROOT),
                   os.path.join(sys.prefix, 'Lib', 'site-packages')]
    return subprocess.Popen(command, stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, close_fds=True,
                            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))


def _retire(child):
    # Called only after explicit return, failed binding or a broken connection.
    # EOF releases the child. Never terminate an unconfirmed script.
    for pipe in (child.stdin, child.stdout):
        try:
            pipe.close()
        except OSError:
            pass
    try:
        child.wait(timeout=.4)
    except subprocess.TimeoutExpired:
        pass


def close_idle():
    with _lock:
        children = list(_idle.values())
        _idle.clear()
        _idle_at.clear()
    for child in children:
        _retire(child)


def retire_stale_idle(max_idle=60.0):
    now = time.monotonic()
    stale = []
    with _lock:
        for channel in list(_idle):
            if now - _idle_at.get(channel, 0.0) >= max_idle:
                stale.append(_idle.pop(channel))
                _idle_at.pop(channel, None)
    for child in stale:
        _retire(child)
    return len(stale)


def prewarm(channel='native'):
    """Start only the interpreter. Do not open Photoshop or reserve a slot."""
    if channel not in ('native', 'view'):
        raise ValueError('Invalid COM worker channel')
    with _lock:
        if channel not in _idle:
            try:
                _idle[channel] = _launch()
                _idle_at[channel] = time.monotonic()
            except OSError:
                logging.warning('Photoshop COM worker prewarm unavailable')


class IsolatedApplication:
    """One lease. Only the worker sees IDispatch, including during ROT lookup."""

    def __init__(self, channel, pid, timeout):
        self.channel = channel
        self.pid = pid
        self.timeout = timeout
        self.child = None
        self.healthy = False
        self.state = ('starting', time.monotonic())

    def _phase(self, phase):
        self.state = (phase, time.monotonic())

    def status(self):
        phase, since = self.state
        return dict(phase=phase, elapsed_ms=int((time.monotonic()-since)*1000),
                    worker_pid=self.child.pid if self.child else None, photoshop_pid=self.pid)

    def __call__(self):
        from .process_integrity import photoshop_identity
        from .uxp_management import photoshop_process_ids
        pids = photoshop_process_ids()
        if len(pids) != 1 or self.pid is not None and pids != (self.pid,):
            raise RuntimeError('无法确认唯一的 Photoshop 进程')
        self.pid = pids[0]
        host = photoshop_identity(self.pid)
        if not host:
            raise RuntimeError('无法核对 Photoshop 进程')
        with _lock:
            child = _idle.pop(self.channel, None)
            _idle_at.pop(self.channel, None)
        if child and child.poll() is not None:
            _retire(child)
            child = None
        self.child = child or _launch()
        self.Path = self._exchange('bind', host=host)
        self.healthy = True
        return self

    def _exchange(self, op, **payload):
        from .photoshop_com_default import PhotoshopComUnavailable
        self._phase(op)
        child = self.child
        identity = secrets.token_hex(16)
        # A stalled binding has never received a script. A release happens
        # strictly after the original return. Never put a timer on a write.
        timer = None
        expired = threading.Event()
        if op != 'script':
            def expire():
                expired.set()
                try:
                    child.kill()
                except OSError:
                    pass
            timer = threading.Timer(self.timeout if op == 'bind' else .5, expire)
            timer.daemon = True
            timer.start()
        try:
            _send(child.stdin, dict(id=identity, op=op, **payload))
            response = _receive(child.stdout)
        except (OSError, EOFError, ValueError) as error:
            self.healthy = False
            self._phase('bind-timeout' if expired.is_set() and op == 'bind' else 'disconnected')
            if expired.is_set():
                raise TimeoutError('Photoshop COM 子进程连接超时') from error
            raise RuntimeError('Photoshop COM 子进程连接中断') from error
        finally:
            if timer:
                timer.cancel()
                timer.join()
        if (expired.is_set() or response.get('id') != identity or response.get('op') != op
                or 'error' in response or 'value' not in response):
            self.healthy = False
            self._phase('rejected')
            if op == 'bind' and response.get('error') == 'PhotoshopComUnavailable':
                raise PhotoshopComUnavailable('当前 Photoshop 版本没有可连接的 COM 入口')
            error = RuntimeError('Photoshop COM 调用失败或回执身份不符')
            error.hresult = response.get('hresult')
            raise error
        self._phase({'bind':'bound', 'script':'returned', 'release':'released'}[op])
        return response['value']

    def DoJavaScript(self, script):
        if not self.healthy:
            raise RuntimeError('COM 连接已失效，未重新提交')
        return self._exchange('script', script=script)

    def close(self):
        if self.child is None:
            return
        if self.healthy:
            try:
                self._exchange('release')
            except (OSError, RuntimeError, ValueError):
                pass
            else:
                with _lock:
                    if self.channel not in _idle:
                        _idle[self.channel] = self.child
                        _idle_at[self.channel] = time.monotonic()
                        return
        _retire(self.child)
