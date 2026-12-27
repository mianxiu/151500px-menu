"""Directory notifications for a single file-mailbox reader."""

from contextlib import contextmanager
import logging
import math
import os
import threading
import time

try:
    import win32api
    import win32con
    import win32event
    import win32process
    from pywintypes import error as WindowsError
except ImportError:
    win32api = None
    WindowsError = OSError


_LOG = logging.getLogger(__name__)
_MAX_TIMEOUT_MS = 0xFFFFFFFE  # The next value, INFINITE, must not reach Win32.


@contextmanager
def group_receipt_thread():
    """Give only a waiting group worker one relative step in BelowNormal.

    Its Windows base level is then 7 (still below a normal process at 8).
    Do not touch the process, affinity, custom thread settings or the event
    loop. This hint must never change publication or recovery semantics.
    """
    thread = None
    try:
        if win32api is not None and win32process.GetPriorityClass(
                win32api.GetCurrentProcess()) == win32process.BELOW_NORMAL_PRIORITY_CLASS:
            current = win32api.GetCurrentThread()
            if win32process.GetThreadPriority(current) == win32process.THREAD_PRIORITY_NORMAL:
                win32process.SetThreadPriority(current, win32process.THREAD_PRIORITY_ABOVE_NORMAL)
                thread = current
    except (OSError, WindowsError):
        _LOG.debug('Group receipt scheduling hint unavailable', exc_info=True)
    try:
        yield thread is not None
    finally:
        if thread is not None:
            try:
                win32process.SetThreadPriority(thread, win32process.THREAD_PRIORITY_NORMAL)
            except (OSError, WindowsError):
                _LOG.error('Cannot restore group receipt thread priority', exc_info=True)


class _WindowsNotification:
    def __init__(self, directory):
        changes = win32con.FILE_NOTIFY_CHANGE_FILE_NAME | win32con.FILE_NOTIFY_CHANGE_LAST_WRITE
        self._change = win32api.FindFirstChangeNotification(os.path.abspath(directory), False, changes)
        try:
            self._wakeup = win32event.CreateEvent(None, False, False, None)
        except BaseException:
            win32api.FindCloseChangeNotification(self._change)
            raise

    def wait(self, milliseconds):
        result = win32event.WaitForMultipleObjects((self._wakeup, self._change), False, milliseconds)
        if result == win32event.WAIT_TIMEOUT:
            return False
        if result == win32event.WAIT_OBJECT_0:
            return True
        if result != win32event.WAIT_OBJECT_0 + 1:
            raise OSError(f'Unexpected directory notification wait result {result}')
        # Rearm before the caller reads the files. Windows records changes that
        # occur between notification and rearm and signals them on the next wait.
        win32api.FindNextChangeNotification(self._change)
        return True

    def wake(self):
        win32event.SetEvent(self._wakeup)

    def close(self):
        try:
            win32api.FindCloseChangeNotification(self._change)
        finally:
            self._wakeup.Close()


def _open_notification(directory):
    if win32api is None:
        return None
    try:
        return _WindowsNotification(directory)
    except (OSError, WindowsError):
        return None


class PluginDataWatcher:
    """Wait for directory activity with a bounded polling fallback.

    Arm the watcher before the first read. Recheck the exact mailbox files after
    every wait, including timeout. A signal does not identify the changed file.
    Use one reader per watcher. Other threads can wake or close it.
    """

    def __init__(self, directory):
        self._notification = _open_notification(directory)
        self._fallback_wakeup = threading.Event()
        self._lock = threading.Lock()
        self._waiting = False
        self._closed = False

    @property
    def notifications_active(self):
        return self._notification is not None

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        self.close()

    def wait(self, timeout=0.025):
        """Return True for activity or a wake, False for timeout or closure."""
        if not 0 <= timeout <= _MAX_TIMEOUT_MS / 1000:
            raise ValueError('Expected a finite, nonnegative directory notification timeout')
        with self._lock:
            if self._closed:
                return False
            if self._waiting:
                raise RuntimeError('Directory notification already has a reader')
            self._waiting = True
            notification = self._notification
        signalled = degraded = False
        try:
            if notification is None:
                signalled = self._fallback_wakeup.wait(timeout)
            else:
                signalled = notification.wait(math.ceil(timeout * 1000))
        except (OSError, WindowsError):
            # A removed directory or a failed rearm requires an immediate
            # rescan, followed by fallback waits for the rest of this watch.
            signalled = degraded = True
        finally:
            with self._lock:
                signalled = signalled or self._fallback_wakeup.is_set()
                self._fallback_wakeup.clear()
                self._waiting = False
                closed = self._closed
                if closed or degraded:
                    self._release_notification()
        return signalled and not closed

    def wake(self):
        with self._lock:
            if not self._closed:
                self._signal_reader()

    def close(self):
        with self._lock:
            if self._closed:
                return
            self._closed = True
            if self._waiting:
                # Closing a handle while WaitForMultipleObjects uses it is
                # undefined. The last wait releases it after being woken.
                self._signal_reader()
            else:
                self._release_notification()

    def _signal_reader(self):
        if self._notification is not None:
            try:
                self._notification.wake()
                return
            except (OSError, WindowsError):
                pass
        self._fallback_wakeup.set()

    def _release_notification(self):
        notification, self._notification = self._notification, None
        if notification is not None:
            try:
                notification.close()
            except (OSError, WindowsError):
                _LOG.debug('Could not release directory notification', exc_info=True)


class PluginDataSignal:
    """A local wake signal which may also follow a live PluginData folder."""

    def __init__(self):
        self._event = threading.Event()
        self._folder = None
        self._watcher = None
        self._source = None
        self._stamp = None

    def follow(self, folder, filename=None):
        # Only the monitoring thread changes the folder. Producers may signal
        # concurrently, and closing an old watcher is safe during those calls.
        source = folder / filename if folder is not None and filename else None
        if self._folder == folder and source == self._source:
            return
        watcher = self._watcher
        self._watcher = PluginDataWatcher(folder) if folder is not None else None
        self._folder = folder
        self._source = source
        # First signal always reaches the reader, including one that raced
        # subscription. A stamp only filters subsequent unrelated writes.
        self._stamp = None
        if watcher is not None:
            watcher.close()

    def set(self):
        self._event.set()
        watcher = self._watcher
        if watcher is not None:
            watcher.wake()

    def clear(self):
        self._event.clear()

    def wait(self, timeout):
        watcher = self._watcher
        if watcher is None:
            return self._event.wait(timeout)
        if self._source is None:
            return self._event.is_set() or watcher.wait(timeout)
        deadline = time.monotonic() + timeout
        while not self._event.is_set():
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not watcher.wait(remaining):
                return self._event.is_set()
            try:
                stat = self._source.stat()
            except OSError:
                self._stamp = None
                return True
            stamp = stat.st_mtime_ns, stat.st_size, stat.st_ino
            if stamp != self._stamp:
                self._stamp = stamp
                return True
        return True
