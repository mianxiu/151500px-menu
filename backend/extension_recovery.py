"""Recovery of local input components. Never launch/quit PS or replay a document command."""
import asyncio
import json
import logging
import time

from .diagnostics import input_report
from .settings import atomic_json


MODES = ('manual', 'reconnect', 'restart')
DESCRIPTIONS = {
    'manual': ('只在你点击时执行额外恢复。重启后台不会关闭 Photoshop。',
               'Additional recovery runs on demand. Restarting the backend leaves Photoshop open.'),
    'reconnect': ('持续异常 8 秒后尝试重连。不会自动重启后台或关闭 Photoshop。',
                  'Try reconnecting after 8 seconds of trouble. The backend and Photoshop stay open.'),
    'restart': ('先重连。异常持续 45 秒且后台空闲、管理页已关闭、Photoshop 在后台时，重启一次后台。不会关闭 Photoshop。',
                'Reconnect first. After 45 seconds of persistent trouble, restart the idle backend once with manager pages closed and Photoshop in the background. Photoshop stays open.'),
}
HINTS = {
    'ready': ('快捷键失灵或输入法抢键时先重连。菜单仍异常时再重启后台。',
              'Reconnect for missed shortcuts or IME conflicts. Restart the backend if problems persist.'),
    'waiting': ('等待 Photoshop 连接。可先检查快捷键，连接后再验证输入法。',
                'Waiting for Photoshop. You can reconnect keys now and verify the IME after connecting.'),
    'paused': ('扩展已暂停，请先恢复扩展。', 'Resume the paused extension first.'),
    'permissions': ('快捷键受到系统限制。请检查权限，确保 Photoshop 以普通权限运行。',
                    'Check permissions and run Photoshop without elevation.'),
    'hook': ('快捷键通道异常。可先重连，通道离线时请重启后台。',
             'The shortcut channel is not responding. Reconnect, or restart the backend if offline.'),
    'binding': ('Photoshop 输入连接异常。请重连后切回画布验证。',
                'Reconnect the input channel, then return to the canvas to verify.'),
    'menu': ('操作菜单未就绪。若持续无法打开，请重启后台。',
             'The menu is not ready. Restart the backend if it stays unavailable.'),
    'pending': ('上次操作结果待核对。重启不会清除记录或重做操作。',
                'Check the previous task. A restart will neither clear nor repeat it.'),
    'unconfirmed': ('输入法状态待核对。请结束编辑后切回画布，仍异常时查看诊断。',
                    'Finish editing and return to the canvas. Check diagnostics if the IME remains unconfirmed.'),
    'busy': ('请先完成当前操作并收起菜单。', 'Finish the current task and close the action menu first.'),
    'plugin': ('请检查扩展组件。重启后台无法重新加载 Photoshop 内的 UXP 插件。',
               'Check the installed extensions. Restarting the backend cannot reload UXP inside Photoshop.'),
}
RESULTS_EN = {
    'renewed': 'Shortcuts reconnected. Return to Photoshop to verify focus and IME protection.',
    'held': 'Release held keys or finish dragging and try again.',
    'offline': 'Shortcut host offline. Try again later or restart the backend.',
    'busy': 'Shortcut channel busy. Try again later.',
    'failed': 'Reconnection failed. Check permissions or restart the backend.',
    'unknown': 'Reconnection unconfirmed. Check diagnostics or restart the backend.',
}
RESULTS = {
    'renewed': '已重连快捷键，已请求重新检查输入法和焦点。请回到 Photoshop 验证。',
    'held': '检测到按键、拖动或恢复进行中，请松开按键后再试。',
    'offline': '快捷键进程未就绪，请稍后重试或重启后台。',
    'busy': '快捷键通道忙，请稍后重试。',
    'failed': '快捷键重连失败，请检查权限或重启后台。',
    'unknown': '尚未收到快捷键重连结果，请查看诊断或重启后台。',
}


def input_fault(status):
    """Only local faults can be remedied by restarting the backend."""
    diag = status.get('input_diagnostics') or {}
    if (not status['settings']['enabled'] or (diag.get('integrity') or {}).get('mismatch')
            or diag.get('hook_blocked') or diag.get('state') in ('blocked', 'unavailable')):
        return ''
    if diag.get('state') in ('stale', 'maintenance-failed', 'stopped', 'starting', 'awaiting-health'):
        return 'hook'
    if status['photoshop'].get('connected') and not status['menu'].get('waiting_for_photoshop'):
        if not status['menu'].get('ready'):
            return 'menu'
        ime = status.get('input_language') or {}
        if status['settings'].get('ime_hook') and ime.get('state') != 'outside' and ime.get('frame_binding') == 'rejected':
            return 'binding'
    return ''


def advice(status):
    ps = status['photoshop']
    diag = status.get('input_diagnostics') or {}
    if (ps.get('uxp_recovery') or {}).get('active'):
        return 'pending'
    if not status['settings']['enabled']:
        return 'paused'
    if (diag.get('integrity') or {}).get('mismatch') or diag.get('hook_blocked'):
        return 'permissions'
    ime = status.get('input_language') or {}
    if ime.get('pending') or ime.get('legacy_pending') or ime.get('frame_binding') == 'pending' or ime.get('policy_residual'):
        return 'unconfirmed'
    fault = input_fault(status)
    if fault:
        return fault
    if not ps.get('connected'):
        return 'waiting'
    if not ps.get('uxp_ready') or (ps.get('uxp_version') and status.get('uxp', {}).get('version')
                                 and ps['uxp_version'] != status['uxp']['version']):
        return 'plugin'
    if ps.get('busy') or status['menu'].get('visible'):
        return 'busy'
    return 'ready'


class ExtensionRecovery:
    def __init__(self, runtime):
        self.path = runtime / 'extension-recovery.json'
        self.mode = 'reconnect'
        self.last_restart = 0
        self.active = False
        self.result = ''
        self.incident = None
        self.attempted = False
        self.retry_after = 0
        self.healthy_since = None
        try:
            saved = json.loads(self.path.read_text('utf-8'))
            if (not isinstance(saved, dict) or saved.get('mode') not in MODES or
                    type(saved.get('last_restart')) is not int or saved['last_restart'] < 0):
                raise ValueError('invalid recovery options')
            self.mode, self.last_restart = saved['mode'], saved['last_restart']
        except FileNotFoundError:
            pass
        except (OSError, ValueError):
            self.mode = 'manual'
            logging.warning('Unreadable recovery options, automatic repair disabled')

    def save(self, mode, stamp):
        atomic_json(self.path, {'mode': mode, 'last_restart': stamp})
        self.mode, self.last_restart = mode, stamp

    def configure(self, args):
        if set(args) != {'mode'} or args['mode'] not in MODES:
            raise ValueError('无效的故障恢复方式')
        self.save(args['mode'], self.last_restart)
        self.incident = None
        self.healthy_since = None
        return {'message': '故障恢复设置已保存', 'message_en': 'Recovery settings saved.', 'mode': self.mode}

    def snapshot(self, status):
        issue = advice(status)
        hint, hint_en = HINTS[issue]
        description, description_en = DESCRIPTIONS[self.mode]
        if self.mode == 'restart' and self.last_restart:
            description = '已触发一次自动重启保护。运行正常满 1 分钟且距上次尝试满 10 分钟后再启用。'
            description_en = 'Automatic restart is paused until one healthy minute and ten minutes since the last attempt.'
        return {'mode': self.mode, 'active': self.active, 'result': self.result,
                'advice': issue, 'hint': hint, 'hint_en': hint_en,
                'description': description, 'description_en': description_en,
                'last': RESULTS.get(self.result,''), 'last_en': RESULTS_EN.get(self.result,''),
                'last_restart': self.last_restart}

    @staticmethod
    def check_idle(app):
        if not app.desktop or not app.preferences.data['enabled']:
            raise RuntimeError('请先启用桌面扩展')
        if app.closing or app.updating or app.restart_preparing:
            raise RuntimeError('后台正在退出或更新')
        app.check_restart()
        d = app.desktop
        ime = d.input_language
        if (d.hold_active or d.preview_input_guard or d.layer_tab_stage or d.restore_pending or
                ime and (ime.policy.pending or ime.policy.owned or ime.report.get('legacy_pending') or
                         ime.report.get('pending') or ime.report.get('policy_residual') or
                         ime.report.get('frame_binding') == 'pending')):
            raise RuntimeError('请先结束当前交互或核对输入法请求')

    async def reconnect(self, app):
        if self.active:
            raise RuntimeError('正在重连，请稍候')
        self.check_idle(app)
        self.active = True
        try:
            self.result = await asyncio.to_thread(app.desktop.request_hook_renew)
            app.status_wake.set()
            logging.info('Input reconnect result: %s', self.result)
            if self.result != 'renewed':
                raise RuntimeError(RESULTS[self.result])
            return {'message': RESULTS[self.result], 'message_en': RESULTS_EN[self.result], 'result': self.result}
        finally:
            self.active = False

    async def observe(self, app, status):
        """Called only by the status worker, never by a status/diagnostics request."""
        if self.mode == 'manual' or self.active or not app.desktop:
            return
        now = time.monotonic()
        fault = input_fault(status)
        if not fault:
            self.incident = None
            # Do not rearm a restart loop on boot or merely because PS went away.
            if self.last_restart and advice(status) == 'ready':
                if self.healthy_since is None:
                    self.healthy_since = now
                elif now-self.healthy_since >= 60 and time.time()-self.last_restart >= 600:
                    self.save(self.mode, 0)
            else:
                self.healthy_since = None
            return
        self.healthy_since = None
        key = (fault, status['input_diagnostics'].get('generation'))
        if key != self.incident:
            self.incident, self.since, self.attempted = key, now, False
            return
        if (now-self.since < 8 or now < self.retry_after or status['photoshop'].get('busy') or
                (status['photoshop'].get('uxp_recovery') or {}).get('active') or
                status['menu'].get('visible') or advice(status) == 'unconfirmed'):
            return
        try:
            self.check_idle(app)
        except RuntimeError:
            return
        if self.attempted and (self.mode != 'restart' or now-self.since < 45 or self.last_restart):
            return
        # A broadcast may have yielded while the host was recovering on its own.
        d = app.desktop
        live = {**status, 'input_diagnostics': input_report(d),
                'input_language': dict(d.input_language.report) if d.input_language else {},
                'menu': {'ready': bool(d.hwnd), 'waiting_for_photoshop': d.photoshop_absent is True}}
        if d.hook_generation != key[1] or input_fault(live) != fault:
            self.incident = None
            return
        if not self.attempted:
            self.retry_after = now+20
            if fault == 'menu':
                app.desktop.window_wake.set()
                self.attempted = True
                return
            try:
                await self.reconnect(app)
            except RuntimeError:
                if self.result in ('held','busy'):
                    return
            self.attempted = True
            return
        # Never interrupt the user's foreground, settings drafts or a recovery.
        control = app.control.process
        if app.clients or control and control.poll() is None or d.photoshop_foreground:
            return
        foreground = d._foreground_summary()['process'].casefold()
        if not foreground or foreground in ('photoshop.exe', 'menuhost.exe'):
            return
        self.check_idle(app)
        self.save(self.mode, int(time.time()))
        logging.warning('Persistent %s failure, requesting one idle backend restart', fault)
        await app.restart_backend()
