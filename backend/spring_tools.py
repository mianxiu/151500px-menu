"""Temporarily disable Photoshop spring-loaded tools for the desktop session."""
import asyncio
import hashlib
import json
import logging
import os
import time
import uuid
from pathlib import Path

from .com_call import ComCall
from .settings import atomic_json
from .uxp_bridge import single_photoshop_identity


# Read again inside the write script. Set a sparse descriptor so other tool
# options (including a delay edited during the session) are never restored.
_SCRIPT = """(function(expected, desired) {
    if (String(app.version).split('.')[0] !== expected) return 'wrong-host';
    var s=stringIDToTypeID, prop=s('toolsPreferences'), key=s('springLoadedTools');
    function target() {
        var r=new ActionReference();
        r.putProperty(s('property'),prop);
        r.putEnumerated(s('application'),s('ordinal'),s('targetEnum'));
        return r;
    }
    function read() {
        var d=executeActionGet(target());
        if (!d.hasKey(prop) || d.getObjectType(prop)!==prop) return null;
        var obj=d.getObjectValue(prop);
        if (!obj.hasKey(key) || obj.getType(key)!==DescValueType.BOOLEANTYPE) return null;
        return !!obj.getBoolean(key);
    }
    var before=read();
    if (before===null) return 'unsupported';
    if (desired===null || before===desired) return before ? 'on' : 'off';
    var cmd=new ActionDescriptor(), value=new ActionDescriptor();
    cmd.putReference(s('null'),target());
    value.putBoolean(key,desired);
    cmd.putObject(s('to'),prop,value);
    executeAction(s('set'),cmd,DialogModes.NO);
    if (read()!==desired) return 'unconfirmed';
    return desired ? 'set-on' : 'set-off';
})"""


def _exchange(ps, major, desired=None):
    return ps.DoJavaScript(_SCRIPT + '(' + json.dumps(major) + ',' + json.dumps(desired) + ')')


def _change(ps, runtime, host, session, major, enable_extension, verify):
    """Called on the bound COM worker. An interrupted write stays unknown."""
    target = os.path.normcase(os.path.normpath(ps.Path))
    if not os.path.isabs(target):
        raise RuntimeError('无法核对 Photoshop 安装路径')
    key = hashlib.sha256((target + '|' + major).encode()).hexdigest()
    path = runtime / 'spring-tools' / (key + '.json')
    record = None
    if path.exists():
        try:
            record = json.loads(path.read_text('utf-8'))
        except ValueError:
            return 'unknown'
        if not (isinstance(record, dict) and record.get('phase') == 'active'
                and record.get('original') is True and record.get('path') == target
                and record.get('major') == major and record.get('id')):
            return 'unknown'
    if not enable_extension and not record:
        return 'idle'

    current = _exchange(ps, major)
    if current == 'unsupported':
        return 'unsupported'
    if current not in ('on', 'off'):
        raise RuntimeError('无法核对 Photoshop 工具首选项')
    if enable_extension and current == 'off':
        return 'active' if record else 'already_off'
    if not enable_extension and current == 'on':
        path.unlink()  # The user already restored the original value.
        return 'restored'

    verify()
    data = dict(path=target, major=major, original=True, host=list(host), session=session,
                id=uuid.uuid4().hex, phase='applying' if enable_extension else 'restoring')
    if record:
        data['previous_id'] = record['id']
    atomic_json(path, data)
    try:
        result = _exchange(ps, major, not enable_extension)
        if enable_extension and result == 'set-off':
            atomic_json(path, {**data, 'phase': 'active'})
            return 'active'
        if enable_extension and result == 'off':
            # Someone switched it off between the two calls. Do not claim it.
            path.unlink()
            return 'already_off'
        if not enable_extension and result in ('on', 'set-on'):
            path.unlink()
            return 'restored'
    except Exception:
        logging.exception('Spring-loaded tools receipt missing for %s', data['id'])
    # Never retry an unconfirmed write or turn an unknown into a success.
    return 'unknown'


class SpringTools:
    def __init__(self, app):
        self.app = app
        self.task = None
        self.state = 'idle'
        self.settled = None
        self.owner = None
        self.retry_at = 0

    def _busy(self):
        app = self.app
        pending = app.bridge.transport.pending
        return (app.operation_lock.locked() or app.bridge.busy or app.bridge._queue
                or pending.value or pending.error or app.bridge.has_active_operation()
                or app._dialog_tasks or app.photoshop_launcher.active or app.stability.active)

    def observe(self, status):
        app = self.app
        if (app.closing or app.stop_event.is_set() or app.restart_preparing or app.updating
                or self.task and not self.task.done() or time.monotonic() < self.retry_at):
            return
        info = status['photoshop']
        enabled = bool(app.preferences.data.get('enabled', True) and status['uxp']['enabled'])
        session = info.get('label_session')
        if not enabled and self.owner:
            session, major, _ = self.owner
        else:
            if not session or enabled and not info.get('uxp_ready'):
                return
            major = str(info.get('photoshop_version', '')).split('.')[0]
            if not major.isdigit():
                return
        if (self.settled == (session, enabled) or self._busy() or app.desktop.visible
                or (info.get('uxp_recovery') or {}).get('active')):
            return
        if not enabled and not self.owner and not (app.runtime / 'spring-tools').is_dir():
            self.settled = (session, False)
            self.state = 'idle'
            return
        self.task = asyncio.create_task(self._run(session, major, enabled))

    def _sync(self, session, major, enabled):
        app = self.app
        host = single_photoshop_identity()
        if not host:
            raise RuntimeError('Photoshop 进程不唯一或已退出')

        def verify():
            if single_photoshop_identity() != host:
                raise RuntimeError('Photoshop 进程已改变')
            # Restoration after UXP is disabled can use the exact process we
            # already bound, including its creation time. Never guess a new one.
            if not enabled and self.owner:
                if self.owner != (session, major, host):
                    raise RuntimeError('原 Photoshop 进程已退出，已保留原设置记录')
                return
            _, heartbeat = app.bridge.transport.menu_binding()
            if (heartbeat.get('session') != session or heartbeat.get('plugin_time_ms', 0) < host[1]
                    or str(heartbeat.get('photoshop_version', '')).split('.')[0] != major):
                raise RuntimeError('Photoshop UXP 会话已改变')
            if enabled and (app.closing or app.stop_event.is_set()
                            or not app.preferences.data.get('enabled', True) or not app.uxp.enabled):
                raise RuntimeError('扩展正在退出或已暂停')

        verify()
        call = ComCall.isolated('native', host[0])
        try:
            def apply(ps):
                verify()
                return _change(ps, app.runtime, host, session, major, enabled, verify)
            return call.submit(apply).result(), host
        finally:
            call.close()

    async def _run(self, session, major, enabled):
        self.state = 'checking' if enabled else 'restoring'
        try:
            async with self.app.operation_lock:
                state, host = await asyncio.to_thread(self._sync, session, major, enabled)
        except Exception as exc:
            self.retry_at = time.monotonic() + 3
            self.state = 'deferred'
            logging.warning('Spring-loaded tools deferred: %s', exc)
            return
        self.settled = (session, enabled)
        self.owner = (session, major, host) if state == 'active' else None
        self.state = state
        logging.log(logging.WARNING if state in ('unknown', 'unsupported') else logging.INFO,
                    'Spring-loaded tools %s for Photoshop %s', state, host)
        self.app.status_wake.set()

    async def close(self):
        if self.task:
            await asyncio.shield(self.task)
        if self.owner:
            if self._busy():
                logging.warning('Spring-loaded tools restore deferred while Photoshop is busy')
                return
            session, major, _ = self.owner
            await self._run(session, major, False)
