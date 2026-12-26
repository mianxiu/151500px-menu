"""Share the existing operation lock with a single foreground Photoshop worker."""
import asyncio
import ctypes
import logging
import time
import uuid

import win32event as events
import win32process


class NativeStyleLock(asyncio.Lock):
    """The semaphore arbitrates writes. The event makes native work visible to locked()."""

    def __init__(self, runtime):
        super().__init__()
        self.runtime = runtime
        self.tag = 'Local\\PxStyle_' + uuid.uuid4().hex
        self.gate = events.CreateSemaphore(None, 1, 1, self.tag)
        unknown = (runtime / 'native-style-pending.json').exists()
        self.active = events.CreateEvent(None, True, unknown, self.tag + '-active')
        if unknown:
            logging.error('Native style result unknown, preserving native-style-pending.json')
        self.binding = None
        self.config = None
        self.selection = self.selection_config = None
        self.closed = False
        self.next_check = 0

    def locked(self):
        return super().locked() or events.WaitForSingleObject(self.active, 0) == events.WAIT_OBJECT_0

    async def acquire(self):
        await super().acquire()
        if (events.WaitForSingleObject(self.active, 0) == events.WAIT_OBJECT_0 or
                events.WaitForSingleObject(self.gate, 0) != events.WAIT_OBJECT_0):
            super().release()
            raise RuntimeError('原生图层操作正在执行或结果待确认，请勿重复操作')
        return True

    def release(self):
        events.ReleaseSemaphore(self.gate, 1)
        super().release()

    def revoke(self):
        previous, self.binding = self.binding, None
        self.config = None
        if previous:
            events.ResetEvent(previous[0])

    def revoke_selection(self):
        previous, self.selection = self.selection, None
        self.selection_config = None
        if previous:
            events.ResetEvent(previous[0])

    def close(self):
        self.closed = True
        self.revoke_selection()
        self.revoke()

    def _grant(self, owner, session):
        pid = win32process.GetWindowThreadProcessId(owner)[1]
        grant = self.tag + '-' + uuid.uuid4().hex
        permit = events.CreateEvent(None, True, True, grant)
        return permit, dict(tag=self.tag, grant=grant, runtime=str(self.runtime),
                            session=session, owner=owner, pid=pid)

    def copied(self, owner, details, session):
        # Called inside operation_lock, after validation of the UXP copy receipt.
        self.revoke()
        if not (details and details.get('executed') and details.get('verified') and
                not details.get('cancelled') and details.get('command') == 'copyStyle' and
                details.get('last_paste_command') == 'pasteStyle' and session and
                details.get('target', {}).get('session') == session):
            return
        try:
            self.binding = self._grant(owner, session)
            self.next_check = 0
        except Exception:
            logging.exception('Native style unavailable, retaining UXP routing')

    def refresh(self, protocol, available, owner=None):
        # Monitor only. Selection is independent of clipboard provenance.
        binding = self.binding
        if self.closed:
            return
        if self.selection and self.selection[1]['owner'] != owner:
            self.revoke_selection()
        if not binding and not owner:
            return
        if events.WaitForSingleObject(self.active, 0) == events.WAIT_OBJECT_0:
            return
        if not available():
            self.config = self.selection_config = None
            return
        if (time.monotonic() < self.next_check and (not binding or self.config)
                and (not owner or self.selection_config)):
            return
        self.next_check = time.monotonic() + .5
        _, session = protocol()
        if self.closed or self.binding is not binding:
            return
        if self.selection and session != self.selection[1]['session']:
            self.revoke_selection()
        if binding and session != binding[1]['session']:
            self.config = None
            if session:
                self.revoke()
            binding = None
        if not session:
            return
        if owner and not self.selection:
            try:
                self.selection = self._grant(owner, session)
            except Exception:
                logging.debug('Selection unavailable, keeping UXP', exc_info=True)
            if self.closed:
                self.revoke_selection()
                return
        ticks = ctypes.windll.kernel32.GetTickCount64
        ticks.restype = ctypes.c_ulonglong
        until = ticks() + 1300
        if self.selection:
            self.selection_config = dict(self.selection[1], until=until)
        if binding and self.binding is binding:
            self.config = dict(binding[1], until=until)
