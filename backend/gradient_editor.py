"""A canvas gradient editor bound to one Photoshop selection and history."""
import asyncio
import hashlib
import json
import logging
import math
import ntpath
import os
import secrets
from contextlib import AsyncExitStack, asynccontextmanager
from dataclasses import dataclass
from pathlib import Path

from .capabilities import UxpCapabilities
from . import gradient_map
from .gradient_css import export_gradient, import_gradient
from .layer_search import require_available
from .layer_context import fresh
from .mask_preview import MaskPreview, dispatch_preview, run_preview
from .operation_target import guarded_script, validate_target
from .paths import overlay_command
from .photoshop_com_default import PhotoshopComUnavailable, running_application
from .settings import atomic_json
from .shape_paint import metadata, parameters
from .shared_gradient_map import SharedMapDock, SharedMapTransportError
from .uxp_management import photoshop_process_ids

VIEW_SCRIPT = r'''(function(){
    var s=stringIDToTypeID,d=app.activeDocument;
    function get(ref, key){
        var r=new ActionReference();r.putProperty(s('property'),s(key));
        r.putEnumerated(s(ref),s('ordinal'),s('targetEnum'));return executeActionGet(r);
    }
    var m=get('document','viewTransform').getList(s('viewTransform')), a=[];
    for(var i=0;i<m.count;i++)a.push(m.getDouble(i));
    var v=get('document','viewInfo').getObjectValue(s('viewInfo')).getObjectValue(s('activeView'));
    function rect(b,unit){
        var a=[],keys=['left','top','right','bottom'];
        for(var i=0;i<4;i++){
            var key=s(keys[i]);
            if(unit && b.getUnitDoubleType(key)!==s('pixelsUnit'))throw Error('Layer bounds are not pixels');
            a.push(unit?b.getUnitDoubleValue(key):b.getDouble(key));
        }
        return '['+a.join(',')+']';
    }
    var bounds='null';
    try{bounds=rect(get('layer','boundsNoEffects').getObjectValue(s('boundsNoEffects')),true);}catch(e){}
    var tool=String(app.currentTool);
    if(!/^[a-zA-Z0-9_.-]{1,96}$/.test(tool))tool='';
    return '{"matrix":['+a.join(',')+'],"viewport":'+rect(v.getObjectValue(s('globalBounds')),false)
        +',"document":['+d.width.as('px')+','+d.height.as('px')+'],"layer":'+bounds+',"tool":"'+tool+'"}';
})();'''


def checked_view(value):
    if not isinstance(value, dict):
        raise ValueError('Photoshop 画布位置不可用')
    def numbers(key, size):
        items = value.get(key)
        if (not isinstance(items, list) or len(items) != size or
                any(type(n) not in (int, float) or abs(n)>1e8 or not math.isfinite(n) for n in items)):
            raise ValueError('Photoshop 画布位置不可用')
        return items
    matrix = numbers('matrix', 6)
    if abs(matrix[0]*matrix[3]-matrix[1]*matrix[2]) < 1e-8:
        raise ValueError('Photoshop 画布变换不可用')
    doc, viewport = numbers('document', 2), numbers('viewport', 4)
    if min(doc) <= 0 or viewport[2] <= viewport[0] or viewport[3] <= viewport[1]:
        raise ValueError('Photoshop 画布范围不可用')
    layer = numbers('layer', 4) if value.get('layer') is not None else None
    result = {'matrix':matrix,'document':doc,'viewport':viewport,'layer':layer}
    tool = value.get('tool')
    if isinstance(tool, str) and tool and len(tool)<=96:
        result['tool'] = tool
    return result

def draft_path(runtime, target, snapshot):
    path = snapshot.get('document_path')
    if isinstance(path, str) and len(path) <= 4096 and ntpath.isabs(path) and ntpath.splitdrive(path)[0]:
        identity = [ntpath.normcase(ntpath.normpath(path)), ntpath.normcase(snapshot.get('document_name','')), target['active_layer_id']]
    else:
        identity = [target['session'], target['document_id'], target['active_layer_id']]
    key = json.dumps([identity, snapshot['baseline']], ensure_ascii=False).encode('utf-8')
    return Path(runtime) / 'gradient-drafts' / (hashlib.sha256(key).hexdigest() + '.json')


def effect_menu_target(snapshot):
    ids, active, session = (snapshot.get(key) for key in ('layer_ids', 'active_layer_id', 'session'))
    if (not isinstance(ids, list) or len(ids) != 1 or not isinstance(session, str) or not session or
            snapshot.get('locked') or snapshot.get('background') or
            (active is not None and (type(active) is not int or active != ids[0]))):
        raise RuntimeError('请选择一个未锁定的 Photoshop 图层')
    target = validate_target({'document_id': snapshot.get('document_id'), 'active_layer_id': ids[0], 'layer_ids': ids})
    return {**target, 'session': session}


def effect_gradient_base(snapshot, target):
    if snapshot.get('available') is not True or snapshot.get('target') != target:
        raise RuntimeError('当前图层没有可编辑的单个叠加渐变，或需要重新加载新版 UXP')
    base = parameters({'revision':snapshot.get('revision'), 'fill':snapshot.get('gradient'),
                       'stroke':{'kind':'solid','enabled':False,'width':0,'rgb':[0,0,0]}})
    if base['fill']['kind'] != 'gradient' or not base['fill']['enabled'] or not base['fill'].get('options'):
        raise RuntimeError('叠加渐变描述符不完整')
    if not isinstance(snapshot.get('color'), dict):
        raise RuntimeError('叠加渐变颜色模式无法核对')
    return base


def checked_draft(base, draft):
    value = parameters(draft)
    if value['revision'] != base['revision'] or value.get('mask') != base.get('mask'):
        raise ValueError('渐变目标已改变，请重新打开')
    for key in ('fill', 'stroke'):
        original = base[key]
        paint = value[key]
        if original['kind'] != 'gradient' and paint != original:
            raise ValueError('非渐变通道保持原样')
        if (paint['kind'], paint['enabled'], paint.get('width')) != (original['kind'], original['enabled'], original.get('width')):
            raise ValueError('渐变编辑保持图层类型和描边宽度')
        if original['kind'] == 'gradient':
            if (set(paint.get('options', {})) != set(original.get('options', {})) or
                    any(name not in paint or any('midpoint' not in stop for stop in paint[name])
                        for name in ('stops', 'opacity_stops'))):
                raise ValueError('渐变草稿缺少轨道或属性')
            channel = original['stops'][0].get('native', {}).get('model')
            if any(stop.get('native', {}).get('model') != channel for stop in paint['stops']):
                raise ValueError('渐变编辑保持原生颜色通道')
    return value


# Loading a draft always substitutes the freshly observed target revision.
# Using the disk-only revision marker keeps the format readable by older backends.
LEGACY_CSS_DRAFT_REVISION = 'legacy-css-draft:v1'


def load_draft(path, base, *, include_css_mode=False):
    if not path.exists():
        return (base, False) if include_css_mode else base
    if path.stat().st_size > 65536:
        raise ValueError('原渐变草稿过大，已保留')
    try:
        value = json.loads(path.read_text('utf-8'))
        for channel in ('fill', 'stroke'):
            if base[channel]['kind'] == 'gradient' and isinstance(value.get(channel), dict):
                options = value[channel].get('options')
                if isinstance(options, dict):
                    for key in ('offset_x', 'offset_y'):
                        if key in base[channel].get('options', {}):
                            options.setdefault(key, base[channel]['options'][key])
        draft = checked_draft(base, {**value, 'revision': base['revision']})
        return (draft, value.get('revision') == LEGACY_CSS_DRAFT_REVISION) if include_css_mode else draft
    except (TypeError, ValueError) as error:
        raise ValueError('原渐变草稿无法读取，已保留') from error


def write_draft(path, value):
    new_file = not path.exists()
    atomic_json(path, value)
    if new_file:
        siblings = [p for p in path.parent.glob('*.json') if p != path and len(p.stem) == 64
                    and all(c in '0123456789abcdef' for c in p.stem) and p.is_file()]
        if len(siblings) >= 128:
            for old in sorted(siblings, key=lambda p: p.stat().st_mtime_ns)[:-127]:
                old.unlink(missing_ok=True)


def map_window_ready(hwnd, owner, generation):
    import ctypes
    from ctypes import wintypes

    if type(generation) is not int or not 0 < generation < 2**53:
        return False
    get_prop = ctypes.windll.user32.GetPropW
    get_prop.argtypes = (wintypes.HWND, wintypes.LPCWSTR)
    get_prop.restype = wintypes.HANDLE
    return (get_prop(hwnd, 'PhotoshopMenu.GradientNavigation.Owner.v1') == owner and
            get_prop(hwnd, 'PhotoshopMenu.GradientMap.ReadyGeneration.v1') == generation)


@dataclass(frozen=True, eq=False)
class GradientWindow:
    """Identity captured once for an opened native editor."""

    process: asyncio.subprocess.Process | None
    hwnd: int
    owner: int
    epoch: int
    shared: SharedMapDock | None = None


class GradientEditor:
    def __init__(self, app):
        self.app = app
        self.process = None
        self.standby = None
        self.hwnd = None
        self.reader = None
        self.window = None
        self.owner = None
        self.target = None
        self.preview = None
        self.compared_preview = None
        self.compare_release_pending = False
        self.view = None
        self.view_read = None
        self.view_generation = 0
        self.initial_preview_attempted = False
        self.resume_preview_after_view = False
        self.cancel_requested = False
        self.overlay_tool = None
        self.baseline = None
        self.revision = None
        self.refresh_revision = False
        self.task = None
        self.lock = asyncio.Lock()
        self.draft_lock = asyncio.Lock()
        self.draft_timer = None
        self.draft_dirty = False
        self.phase = 'closed'
        self.message = ''
        self.effect_target = False
        self.map_context = None
        self.map_generation = None
        self.shared_map_generation = 0
        self.live = False
        self.tint = ''
        self.legacy_preview = False
        self.legacy_css_draft = False
        self.legacy_css_token = None
        self.clipboard = None

    def owns_overlay(self, root):
        if self.map_context or root != self.owner or self.phase not in ('editing','preview') or not self.in_scope():
            return False
        import ctypes
        owner = ctypes.windll.user32.GetPropW
        owner.restype = ctypes.c_void_p
        return owner(ctypes.c_void_p(self.hwnd), 'PhotoshopMenu.GradientNavigation.Owner.v1') == root

    async def send(self, event):
        process, window = self.process, self.window
        if not process or process.returncode is not None:
            return
        try:
            process.stdin.write((json.dumps(event, ensure_ascii=False)+'\n').encode('utf-8'))
            await asyncio.wait_for(process.stdin.drain(), 2)
        except (OSError, asyncio.TimeoutError):
            process.stdin.close()
            if self.process is process and self.window is window and self.preview:
                self.preview.cancel()

    async def send_state(self, ack=False):
        shared = self.window.shared if self.window else None
        if shared is not None:
            try:
                await shared.send_state(self.phase, ack=ack, message=self.message[:1000])
            except SharedMapTransportError:
                logging.warning('Shared Gradient Map state was not confirmed', exc_info=True)
            return
        await self.send({'type':'gradient.state','phase':self.phase,'message':self.message,'ack':ack,
                         'live':self.live, **self.map_tags()})

    def map_tags(self):
        return {'map_mode': True, 'map_generation': self.map_generation} if self.map_context else {}

    def clipboard_for_document(self):
        if self.clipboard and self.clipboard['color'] == json.loads(self.baseline)['color']:
            return self.clipboard['paint']
        return None

    async def copy_gradient(self, event):
        self.require_focus()
        channel = event.get('channel')
        if self.phase not in ('editing', 'preview') or channel not in ('fill', 'stroke'):
            raise ValueError('渐变已结束，无法复制')
        paint = checked_draft(self.base, event.get('draft'))[channel]
        if paint['kind'] != 'gradient':
            raise ValueError('请选择渐变通道')
        paint = {key:value for key,value in paint.items() if key not in ('width','enabled')}
        paint['stops'] = [{key:value for key,value in stop.items() if key!='origin'} for stop in paint['stops']]
        self.clipboard = {'channel':channel, 'paint':paint, 'color':json.loads(self.baseline)['color']}
        self.app.status_wake.set()

    def css_clipboard(self, event, action):
        self.require_focus()
        channel = event.get('channel')
        if self.phase not in ('editing', 'preview') or channel not in ('fill', 'stroke'):
            raise ValueError('渐变已结束，无法操作 CSS')
        draft = checked_draft(self.base, event.get('draft'))
        selected = draft[channel]
        if selected['kind'] != 'gradient' or any('rgb' not in stop for stop in selected['stops']):
            raise ValueError('CSS 渐变仅支持 RGB 通道')
        options = selected.get('options', {})
        view = self.view
        width, height = view['document'] if view else (0., 0.)
        if view and self.vector and options.get('align'):
            bounds = view['layer']
            if bounds and bounds[2] > bounds[0] and bounds[3] > bounds[1]:
                width, height = bounds[2] - bounds[0], bounds[3] - bounds[1]
            else:
                width, height = 0., 0.
        if action == 'gradient.css.copy':
            return {'text':export_gradient(selected, width, height), 'message':'已复制 CSS 渐变'}
        if self.legacy_preview and self.preview is not None:
            raise RuntimeError('旧版 Photoshop 正在预览，请结束当前预览后再粘贴 CSS')
        imported = import_gradient(event.get('text'), width, height)
        imported_options = imported['options']
        for key in ('offset_x', 'offset_y'):
            if imported_options[key] and key not in options:
                raise ValueError('当前渐变通道无法保留 CSS 渐变偏移')
        draft[channel] = {**selected, 'stops':imported['stops'], 'opacity_stops':imported['opacity_stops'],
                          'method':imported['method'], 'options':{
                              key:imported_options.get(key, value) if key != 'align' else value
                              for key,value in options.items()}}
        paint = checked_draft(self.base, draft)[channel]
        response = {'paint':paint, 'message':'CSS 渐变已载入草稿'}
        if self.legacy_preview and paint != selected:
            if not self.legacy_css_draft:
                generation = event.get('generation')
                if type(generation) is not int or not 0 < generation < 2**64:
                    raise ValueError('CSS 渐变编辑状态已改变')
                # Native echoes this only after accepting the reply for its current channel and paint revision.
                self.legacy_css_token = secrets.token_hex(16)
                response['legacy_css_token'] = self.legacy_css_token
            response['message'] = 'CSS 渐变已载入本地草稿，应用后写入 Photoshop'
        return response

    def held_navigation(self):
        """Identify a held tool on this editor's focused Photoshop canvas."""
        import ctypes
        import win32api
        gui = self.app.desktop.gui
        user = ctypes.windll.user32
        down = lambda key: win32api.GetAsyncKeyState(key) & 0x8000
        if any(map(down, (16, 17, 18, 20, 32, 91, 92))):
            return None
        zoom, rotate = down(ord('Z')), down(ord('R'))
        if zoom == rotate:
            return None
        front = gui.GetForegroundWindow()
        image = user.GetPropW(self.hwnd, 'PhotoshopMenu.GradientNavigation.Image.v1')
        if (not image or not gui.IsWindowVisible(image) or not gui.IsWindowVisible(self.hwnd) or
                user.GetPropW(self.hwnd, 'PhotoshopMenu.GradientNavigation.EditorIdle.v1') != self.owner or
                gui.GetAncestor(image, 2) != front or gui.GetAncestor(front, 3) != self.owner or
                self.app.desktop.panel_context.focus_window(front) not in (image, gui.GetParent(image))):
            return None
        return 'zoomTool' if zoom else 'rotateTool'

    async def read_view(self, restore_tool=None, *, focus_return=False, navigation=None):
        bridge = self.app.bridge
        body = VIEW_SCRIPT
        if restore_tool:
            body = ("(function(){var tool=app.currentTool, previous="+json.dumps(restore_tool)+";"
                    " if(tool!==previous && (tool==='zoomTool'||tool==='handTool'||tool==='rotateTool')) app.currentTool=previous;})();\n"+body)
        if navigation:
            tool, generation = navigation
            if tool not in ('zoomTool','rotateTool') or not self.legacy_preview or not self.overlay_tool:
                raise ValueError('无效的渐变临时导航工具')
            # A modal preview can consume the first Z/R. Only supply the
            # temporary tool if Photoshop still has the original one.
            body = ("if(app.currentTool==="+json.dumps(self.overlay_tool)+")app.currentTool="+
                    json.dumps(tool)+";\n"+body)
        script = guarded_script(body, self.target)
        def capture():
            self.require_focus()
            _, heartbeat = bridge.transport.observe()
            if heartbeat.get('session') != self.target['session']:
                raise RuntimeError('Photoshop 会话已改变')
            import win32process
            owner_pid = win32process.GetWindowThreadProcessId(self.owner)[1]
            def inspect_view():
                if not owner_pid or photoshop_process_ids() != (owner_pid,):
                    raise RuntimeError('无法确认唯一的 Photoshop 进程')
                response = bridge.transport.call('inspect', gradient_view_target=self.target)
                if response.get('session') != self.target['session'] or photoshop_process_ids() != (owner_pid,):
                    raise RuntimeError('Photoshop 会话已改变')
                view = checked_view(response.get('gradient_view'))
                if restore_tool and view.get('tool') in ('handTool','zoomTool','rotateTool') and view['tool'] != restore_tool:
                    raise RuntimeError('Photoshop 临时导航工具尚未恢复')
                return view
            # COM can repeatedly raise the workspace in front of the dock during focus return.
            if focus_return and UxpCapabilities.from_heartbeat(heartbeat).gradient_view:
                return inspect_view()
            try:
                application = running_application(bridge._application, owner_pid)
            except PhotoshopComUnavailable:
                return inspect_view()
            if navigation:
                self.require_focus()
                if (self.view_generation != generation or self.phase != 'editing' or self.cancel_requested or
                        self.held_navigation() != tool or photoshop_process_ids() != (owner_pid,)):
                    return None
            value = checked_view(json.loads(application.DoJavaScript(script)))
            if photoshop_process_ids() != (owner_pid,):
                raise RuntimeError('Photoshop 会话已改变')
            return value
        if self.view_read and not self.view_read.done():
            raise RuntimeError('上一项 Photoshop 画布读取尚未退出')
        self.view_read = asyncio.get_running_loop().run_in_executor(bridge.executor, capture)
        self.view_read.add_done_callback(lambda future: None if future.cancelled() else future.exception())
        return await asyncio.wait_for(asyncio.shield(self.view_read), 2)

    async def prepare_window(self, desktop, owner=None):
        import win32process
        with (Path(self.app.runtime)/'gradient-window.log').open('ab') as log:
            command = overlay_command(desktop.url, desktop.token, self.app.runtime)
            process = await asyncio.create_subprocess_exec(
                *command, '--gradient-window', '--gradient-anchor', str(desktop.hwnd),
                '--gradient-owner', str(self.owner if owner is None else owner),
                '--render-mode', desktop.settings.get('render_mode','cpu'),
                stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, stderr=log, creationflags=0x08000000)
        try:
            line = await asyncio.wait_for(process.stdout.readline(), 10)
            if not line:
                raise RuntimeError('原生渐变窗口在交接前退出')
            event = json.loads(line)
            hwnd = event.get('hwnd')
            if (event.get('type') != 'ready' or event.get('pid') != process.pid or type(hwnd) is not int
                or not desktop.gui.IsWindow(hwnd) or win32process.GetWindowThreadProcessId(hwnd)[1] != process.pid
                or desktop.gui.GetClassName(hwnd) != 'PhotoshopGradientImGui'):
                raise RuntimeError('原生渐变窗口身份校验失败')
            return process, hwnd
        except BaseException:
            process.stdin.close()
            raise

    @asynccontextmanager
    async def warming_window(self, desktop, owner):
        self.reader = None
        warmup = None
        if self.standby:
            key, pending = self.standby
            self.standby = None
            if key == self.window_key(desktop, owner) and self.usable_window(pending):
                warmup = pending
            else:
                pending.add_done_callback(self.discard_window)
        if warmup is None:
            warmup = asyncio.create_task(self.prepare_window(desktop, owner))
        try:
            yield warmup
        finally:
            await asyncio.gather(warmup, return_exceptions=True)
            if not self.reader:
                self.discard_window(warmup)
                if self.hwnd and desktop.gradient_window == (self.hwnd, owner):
                    desktop.gradient_window = (0, 0)
                    self.hwnd = None
                    await asyncio.to_thread(desktop.sync_native)

    @staticmethod
    def usable_window(pending):
        return (not pending.done() or
                not pending.cancelled() and pending.exception() is None and pending.result()[0].returncode is None)

    @staticmethod
    def discard_window(warmup):
        if not warmup.cancelled() and not warmup.exception():
            warmup.result()[0].stdin.close()

    @staticmethod
    def window_key(desktop, owner):
        import win32process
        return (owner, win32process.GetWindowThreadProcessId(owner)[1], desktop.hwnd,
                desktop.settings.get('render_mode', 'cpu'))

    @staticmethod
    def shared_offer_enabled(desktop):
        return (os.environ.get('PX_MENU_SHARED_GRADIENT_OFFER_TRIAL') == '1' and
                getattr(desktop, 'shared_gradient_offer', False) is True)

    def prewarm(self, desktop, owner=None, *, legacy=False):
        if not desktop.settings.get('gradient_direct_overlay') or not desktop.hwnd:
            if self.standby:
                self.standby[1].add_done_callback(self.discard_window)
                self.standby = None
            return
        if not legacy and self.shared_offer_enabled(desktop):
            return
        if self.lock.locked() or self.process and self.process.returncode is None:
            return
        if owner is None:
            if desktop.visible:
                return
            owner = desktop._workspace_root(desktop.gui.GetForegroundWindow())
        if not owner:
            if self.standby and not desktop.gui.IsWindow(self.standby[0][0]):
                self.standby[1].add_done_callback(self.discard_window)
                self.standby = None
            return
        key = self.window_key(desktop, owner)
        if self.standby:
            previous, pending = self.standby
            if previous == key and self.usable_window(pending):
                return
            pending.add_done_callback(self.discard_window)
        self.standby = key, asyncio.create_task(self.prepare_window(desktop, owner))

    def _offer_event(self, desktop, epoch, channel):
        status = self.app.bridge._status_snapshot()
        event = {'type':'gradient.offer','epoch':epoch,'theme':status.get('ui_theme') or 'dark-gray',
                 'font':status.get('ui_font_size') or 'small'}
        snapshot = desktop.menu_layer_context or {}
        active = desktop.layer_context or {}
        if (channel in ('fill','stroke') and fresh(active) and
                all(snapshot.get(key)==active.get(key) for key in ('session','document_id','layer_ids'))):
            paint = metadata(snapshot.get('shape_editor')).get(channel, {})
            if paint.get('kind') == 'gradient':
                event['paint'] = paint
        return event

    async def offer(self, epoch, channel='fill', *, legacy=False):
        desktop = self.app.desktop
        owner = desktop.target
        def current():
            return (desktop.visible and desktop.menu_epoch == epoch and desktop.target == owner and
                    desktop.color_editor_active and desktop.settings.get('gradient_direct_overlay'))
        if not current():
            return
        if not legacy and self.shared_offer_enabled(desktop):
            event = self._offer_event(desktop, epoch, channel)
            if desktop._send_menu_event({**event, 'type':'gradient.offer.shared', 'owner':owner, 'channel':channel}):
                if self.standby:
                    self.standby[1].add_done_callback(self.discard_window)
                    self.standby = None
                return
            if not current():
                return
        self.prewarm(desktop, owner, legacy=True)
        standby = self.standby
        if not standby:
            return
        try:
            process, _ = await asyncio.shield(standby[1])
        except asyncio.CancelledError:
            if not standby[1].cancelled() or asyncio.current_task().cancelling():
                raise
            return
        except Exception:
            logging.warning('Gradient offer window preparation failed', exc_info=True)
            return
        if self.standby is standby and current() and process.returncode is None:
            event = self._offer_event(desktop, epoch, channel)
            process.stdin.write((json.dumps(event)+'\n').encode())
            await asyncio.wait_for(process.stdin.drain(),2)

    @staticmethod
    def require_loading_menu(desktop, menu, owner, epoch):
        if (not desktop.visible or (desktop.hwnd, desktop.menu_epoch, desktop.target) != (menu, epoch, owner) or
                not desktop.gui.IsWindow(menu) or not desktop.gui.IsWindowVisible(menu) or
                desktop.gui.GetWindow(menu, 4) != owner):
            raise RuntimeError('菜单或 Photoshop 工作区已改变')

    async def focus_loading_workspace(self, desktop, menu, owner, epoch, snapshot):
        def require_menu():
            self.require_loading_menu(desktop, menu, owner, epoch)

        def require_workspace_focus():
            require_menu()
            if desktop._workspace_root(desktop.gui.GetForegroundWindow()) != owner:
                raise RuntimeError('Photoshop 工作区未取得焦点，渐变未打开')
            desktop.require_action_focus()
            require_menu()
            if desktop._workspace_root(desktop.gui.GetForegroundWindow()) != owner:
                raise RuntimeError('Photoshop 工作区未取得焦点，渐变未打开')

        require_menu()
        layer_ids = snapshot.get('layer_ids')
        frozen = {key:snapshot.get(key) for key in ('session', 'document_id', 'active_layer_id')}
        frozen['layer_ids'] = list(layer_ids) if isinstance(layer_ids, list) else []
        foreground = desktop.gui.GetForegroundWindow()
        timed_out = False
        if desktop._is_menu_window(foreground):
            from pywintypes import error as win32_error

            try:
                await asyncio.to_thread(desktop.gui.SendMessageTimeout, menu, 0x8019, owner, 0, 2, 500)
            except win32_error as error:
                if error.winerror != 1460:
                    raise
                # The receiver can finish a timed-out SendMessageTimeout
                # delivery. Observe the resulting focus without replaying it.
                timed_out = True
            for _ in range(50):
                require_menu()
                foreground = desktop.gui.GetForegroundWindow()
                if desktop._workspace_root(foreground) == owner:
                    break
                if not desktop._is_menu_window(foreground):
                    raise RuntimeError('Photoshop 工作区未取得焦点，渐变未打开')
                await asyncio.sleep(.01)
        await asyncio.to_thread(require_workspace_focus)
        if timed_out:
            if frozen['active_layer_id'] is None and len(frozen['layer_ids']) == 1:
                frozen['active_layer_id'] = frozen['layer_ids'][0]
            expected = validate_target(frozen)
            session = frozen['session']
            if not isinstance(session, str) or not session:
                raise RuntimeError('渐变选择或 UXP 会话无法核对')
            result = await asyncio.to_thread(self.app.bridge.transport.call, 'capture', expected_session=session,
                                             before_publish=require_workspace_focus, timeout=6)
            await asyncio.to_thread(require_workspace_focus)
            current = result.get('target') or {}
            if current.get('session') != session or validate_target(current) != expected:
                raise RuntimeError('渐变目标已改变，本次未修改')
            logging.info('Gradient focus handoff verified after Win32 timeout')
        if desktop.input_focus:
            desktop.input_focus.refresh()
        if desktop.input_language:
            desktop.input_language.wake.set()

    async def show_loading(self, desktop, epoch, warmup):
        menu, owner = desktop.hwnd, self.owner
        snapshot = desktop.menu_layer_context or {}
        process, hwnd = await asyncio.shield(warmup)
        self.process = process
        try:
            self.require_loading_menu(desktop, menu, owner, epoch)
            await asyncio.to_thread(desktop.require_action_focus)
            self.hwnd = hwnd
            await asyncio.to_thread(desktop.register_gradient_window, hwnd, owner)
            await self.focus_loading_workspace(desktop, menu, owner, epoch, snapshot)
            await self.send({'type':'gradient.loading','epoch':epoch,'theme':self.theme,'font':self.font})
        except BaseException:
            process.stdin.close()
            raise

    async def start_window(self, desktop, epoch, warmup):
        process, hwnd = await warmup
        try:
            if (not desktop.visible or desktop.menu_epoch != epoch or desktop.target != self.owner or
                    process.returncode is not None or not desktop.gui.IsWindow(hwnd)):
                raise RuntimeError('渐变加载已取消')
            await self.send({'type':'gradient.open','phase':self.phase,'message':self.message,'draft':self.draft,'base':self.base,
                             'title':self.title,'live':self.live,'theme':self.theme,'font':self.font,'channel':self.channel,
                             'legacy_preview':self.legacy_preview,'clipboard':None if self.map_context else self.clipboard_for_document(),
                             'vector':self.vector,'layer_tint':self.tint if len(self.target['layer_ids'])==1 else '',
                             **self.map_tags()})
            for _ in range(200):
                if self.map_context:
                    if not desktop.visible or desktop.menu_epoch != epoch or desktop.target != self.owner:
                        raise RuntimeError('菜单或 Photoshop 工作区已改变')
                    if not desktop.gui.IsWindow(hwnd):
                        raise RuntimeError('原生渐变映射窗口在就绪前退出')
                    if desktop.gui.IsWindowVisible(hwnd) and map_window_ready(hwnd, self.owner, self.map_generation):
                        break
                elif desktop.gui.IsWindowVisible(hwnd):
                    break
                if process.returncode is not None:raise RuntimeError('原生渐变窗口已退出')
                await asyncio.sleep(.01)
            else:
                raise RuntimeError('原生渐变映射窗口未完成就绪确认' if self.map_context else '原生渐变窗口未显示')
            self.window = GradientWindow(process, hwnd, self.owner, epoch)
            self.reader = asyncio.create_task(self.read_window(self.window))
        except Exception:
            process.stdin.close()
            if desktop.gradient_window == (self.hwnd, self.owner):
                desktop.gradient_window = (0, 0)
                await asyncio.to_thread(desktop.sync_native)
            raise

    async def start_shared_window(self, desktop, epoch, menu):
        owner = self.owner
        await self.focus_loading_workspace(desktop, menu, owner, epoch, self.target)
        dock = await desktop.open_shared_gradient_map(
            owner, epoch, self.map_generation, self.draft, self.base, self.target)
        if dock is None:
            raise RuntimeError('共享渐变映射宿主已改变，本次未打开')
        try:
            hwnd = await dock.wait_ready()
            self.require_loading_menu(desktop, menu, owner, epoch)
            await asyncio.to_thread(desktop.register_gradient_window, hwnd, owner)
            _, observed = await self.inspect_map_target(desktop, epoch, owner, menu, self.target)
            self.require_loading_menu(desktop, menu, owner, epoch)
            # Each inspect mints a new revision. The original revision remains
            # bound to the cached raw descriptor and the pending write contract.
            if any(observed[key] != self.map_context[key] for key in ('history_id', 'gradient')):
                raise RuntimeError('渐变映射已改变，请重新打开编辑')
            await dock.arm()
            if not dock.is_live():
                raise RuntimeError('共享渐变映射窗口已失效，本次未打开')
        except BaseException:
            if dock.hwnd:
                try:
                    await dock.send_state('closing', ack=True)
                    await dock.wait_closed()
                except (SharedMapTransportError, asyncio.TimeoutError):
                    logging.warning('Shared Gradient Map setup ended without a close receipt', exc_info=True)
                if desktop.gradient_window == (dock.hwnd, owner):
                    desktop.gradient_window = (0, 0)
                    await asyncio.to_thread(desktop.sync_native)
            raise
        self.process, self.hwnd = None, hwnd
        self.window = GradientWindow(None, hwnd, owner, epoch, dock)
        self.reader = asyncio.create_task(self.read_window(self.window))

    def owns_window(self, window):
        return (self.window is window and self.process is window.process and
                self.hwnd == window.hwnd and self.owner == window.owner)

    async def watch_tint_target(self, window):
        confirmed = visible = False
        while self.owns_window(window) and window.process.returncode is None:
            context = self.app.desktop.layer_context
            current = fresh(context)
            if current:
                confirmed = all(context.get(key)==self.target[key] for key in
                                ('session','document_id','layer_ids'))
            # The modal preview owns the already checked target while host observations are suspended.
            trusted = confirmed and (current or self.phase == 'preview' and self.preview is not None)
            if trusted or visible:
                await self.send({'type':'gradient.layer','verified':trusted})
            visible = trusted
            await asyncio.sleep(.3)

    async def compare_original(self, active):
        if type(active) is not bool:
            raise ValueError('无效渐变对比状态')
        async with self.lock:
            preview = self.preview
            if self.compared_preview is not preview:
                self.compared_preview = None
                self.compare_release_pending = False
            if not self.live or not preview or self.phase != 'preview':
                return
            if active == (self.compared_preview is preview):
                if active:
                    self.compare_release_pending = False
                return
            self.compare_release_pending = not active
            if not self.in_scope():
                return
            try:
                await asyncio.to_thread(self.require_focus)
            except (RuntimeError, OSError):
                return
            value = self.base if active else self.draft
            if preview.update({**value, 'revision': self.revision or value['revision']}, immediate=True):
                self.compared_preview = preview if active else None
                self.compare_release_pending = False

    async def read_window(self, window):
        tint_task = view_task = None
        try:
            if self.owns_window(window) and self.tint and len(self.target['layer_ids']) == 1:
                tint_task = asyncio.create_task(self.watch_tint_target(window))
            # The saved overlay can request a view while open() still owns the Photoshop operation lock.
            async with self.lock:
                pass
            while self.owns_window(window):
                if window.shared:
                    event = await window.shared.next_event()
                else:
                    line = await window.process.stdout.readline()
                    event = json.loads(line) if line else None
                if event is None or not self.owns_window(window):
                    break
                view_task = await self.dispatch_window_event(window, event, view_task)
        except (OSError, ValueError, SharedMapTransportError):
            logging.exception('Native gradient window stream ended')
        finally:
            await self.finish_window_transport(window, tint_task, view_task)

    async def dispatch_window_event(self, window, event, view_task):
        if not self.owns_window(window):
            return view_task
        action = event.get('type')
        if self.map_context and (
            action not in ('gradient.update','gradient.apply','gradient.cancel') or
            type(event.get('map_generation')) is not int or event['map_generation'] != self.map_generation
        ):
            return view_task
        if action == 'gradient.compare':
            await self.compare_original(event.get('active'))
            return view_task
        if action == 'gradient.flush':
            if self.preview and self.legacy_preview:
                self.preview.release_drag()
            await self.flush_draft()
            return view_task
        if action in ('gradient.cancel', 'gradient.unavailable'):
            self.view_generation += 1
        elif view_task:
            await view_task
            view_task = None
            if not self.owns_window(window):
                return None
        if action == 'gradient.view':
            return asyncio.create_task(self.request_view(event))
        if action == 'gradient.copy':
            try:
                await self.copy_gradient(event)
                message = '已复制渐变'
            except (RuntimeError, ValueError, OSError) as error:
                message = str(error)
            await self.send({'type':'gradient.clipboard','paint':self.clipboard_for_document(),'message':message})
            return view_task
        if action in ('gradient.css.copy', 'gradient.css.paste'):
            try:
                response = self.css_clipboard(event, action)
            except (RuntimeError, ValueError, OSError) as error:
                response = {'message':str(error)}
            await self.send({'type':'gradient.css.clipboard', 'channel':event.get('channel'),
                             'generation':event.get('generation'), **response})
            return view_task
        if action == 'gradient.unavailable':
            self.message = str(event.get('message', '画布叠加不可用'))[:1000]
            logging.warning('Gradient overlay unavailable: %s', self.message)
            self.app.desktop._send_menu_event({'type':'gradient.open.failed',
                'epoch':window.epoch,'message':self.message})
            await self.request('gradient.cancel', event)
            await self.send_state(ack=True)
            return view_task
        if action not in ('gradient.update','gradient.apply','gradient.cancel'):
            raise ValueError('无效渐变窗口事件')
        try:
            await self.request(action, event)
        except (RuntimeError, ValueError, OSError) as error:
            self.message = str(error)
            if action != 'gradient.update' and self.phase not in ('closing','applying','closed'):
                self.phase = 'error'
            logging.warning('Gradient window action %s refused: %s', action, error)
        await self.send_state(ack=True)
        return view_task

    async def finish_window_transport(self, window, tint_task, view_task):
        if self.owns_window(window):
            self.view_generation += 1
        if tint_task:
            tint_task.cancel()
            await asyncio.gather(tint_task, return_exceptions=True)
        if window.process:
            window.process.stdin.close()
        owns_close = self.owns_window(window)
        if owns_close:
            desktop = self.app.desktop
            self.hwnd = None
            if self.preview:
                if self.phase not in ('applying', 'closing'):
                    self.phase = 'closing'
                    self.preview.cancel()
            elif not self.task or self.task.done():
                self.phase = 'closed'
            if desktop.gradient_window == (window.hwnd, window.owner):
                desktop.gradient_window = (0, 0)
                if desktop.input_focus:
                    desktop.input_focus.refresh()
                await asyncio.to_thread(desktop.sync_native)
        if view_task:
            await asyncio.gather(view_task, return_exceptions=True)
        if owns_close and self.window is window:
            try:
                await self.flush_draft()
            finally:
                if self.window is window:
                    self.window = None

    async def suspend_for_frame(self, owner):
        async with self.lock:
            if not self.owns_overlay(owner):
                raise RuntimeError('渐变窗口或 Photoshop 目标已改变')
            self.view_generation += 1
            await self.send({'type':'gradient.focus','active':True})
            preview = self.preview
            if preview is not None and self.phase == 'preview':
                preview.cancel()
                await asyncio.wait_for(asyncio.shield(self.task), 8)
            if self.phase != 'editing' or self.app.operation_lock.locked() or self.app.bridge.busy:
                raise RuntimeError('渐变预览尚未结束，本次未聚焦')
            if preview is not None:
                self.resume_preview_after_view = not self.legacy_preview

    async def request_view(self, event):
        generation = self.view_generation
        serial, refresh = event.get('serial'), event.get('refresh')
        tracking = event.get('tracking', False)
        entering = event.get('entering', False)
        focus_return = event.get('focus_return', False)
        if (type(serial) is not int or not 0 < serial < 2**31 or
                type(refresh) is not bool or type(tracking) is not bool or type(entering) is not bool or
                type(focus_return) is not bool or (tracking or focus_return) and (not refresh or entering) or
                tracking and focus_return):
            raise ValueError('无效画布位置请求')
        message, view, retry = '', None, False
        try:
            self.require_focus()
            if self.phase not in ('editing','preview'):
                raise RuntimeError('渐变事务尚未就绪')
            if refresh and self.preview and not focus_return:
                # The old host owns COM until the preview returns. End just the
                # transient preview before an independent, fresh view read.
                navigation = self.held_navigation() if tracking and self.legacy_preview and self.overlay_tool else None
                self.preview.cancel()
                await asyncio.wait_for(asyncio.shield(self.task), 8)
                if generation != self.view_generation:
                    return
                if self.phase != 'editing':
                    raise RuntimeError('原渐变恢复未确认')
                self.resume_preview_after_view = not self.legacy_preview
                if navigation and not self.cancel_requested and self.held_navigation() == navigation:
                    self.require_focus()
                    require_available(self.app)
                    async with self.app.operation_lock:
                        if generation == self.view_generation and self.phase == 'editing' and not self.cancel_requested:
                            await self.read_view(navigation=(navigation, generation))
            if tracking:
                # Reading through COM while Space is held can interrupt Photoshop's temporary Hand tool.
                await self.send({'type':'gradient.view','serial':serial,'tracking':True})
                return
            if not self.preview:
                require_available(self.app)
                async with self.app.operation_lock:
                    if self.phase != 'editing' or self.cancel_requested:
                        return
                    try:
                        if focus_return:
                            observed = await self.read_view(focus_return=True)
                        elif refresh and not entering and self.overlay_tool:
                            observed = await self.read_view(self.overlay_tool)
                        else:
                            observed = await self.read_view()
                        if generation != self.view_generation:
                            return
                        self.view = observed
                    except Exception as error:
                        # RPC_E_CALL_REJECTED and RPC_E_SERVERCALL_RETRYLATER
                        retry = getattr(error, 'hresult', None) in (-2147418111, -2147417846)
                        raise
            if generation != self.view_generation or self.phase not in ('editing', 'preview') or self.cancel_requested:
                return
            self.require_focus()
            view = self.view
            if view:
                tool = view.get('tool')
                if (not entering and tool and self.overlay_tool and tool != self.overlay_tool and
                        tool not in ('handTool','zoomTool','rotateTool')):
                    await self.send({'type':'gradient.view','serial':serial,'tool_changed':True})
                    return
                if entering or self.overlay_tool is None:
                    self.overlay_tool = tool
        except Exception as error:
            logging.info('Gradient canvas view unavailable: %s', error)
            message = '无法核对当前画布位置，请重新打开渐变编辑'
        if generation != self.view_generation:
            return
        if focus_return and view and self.compare_release_pending:
            await self.compare_original(False)
        response = {'type':'gradient.view','serial':serial,'view':view,'message':message}
        if retry:
            response['retry'] = True
        if tracking:
            response['tracking'] = True
        await self.send(response)
        # Legacy COM keeps the Photoshop UI thread in a modal script during
        # preview. Showing a saved draft must leave that thread available for
        # the first navigation key. Only a new edit can start that preview.
        if (generation == self.view_generation and not self.legacy_preview and (entering and not self.initial_preview_attempted or self.resume_preview_after_view)
                and self.live and view is not None
                and self.phase == 'editing' and not self.cancel_requested and self.draft != self.base):
            self.initial_preview_attempted = True
            self.resume_preview_after_view = False
            try:
                await self.request('gradient.update', {'draft':self.draft}, view_generation=generation)
            except (RuntimeError, ValueError, OSError) as error:
                self.message = str(error)
            await self.send_state()

    def in_scope(self):
        desktop = self.app.desktop
        if not self.hwnd or not desktop._is_photoshop(self.owner):
            return False
        shared = self.window.shared if self.window else None
        if shared:
            if not shared.is_live():
                return False
        elif (not self.process or self.process.returncode is not None or
              not desktop.gui.IsWindowVisible(self.hwnd) or desktop.gui.IsIconic(self.hwnd)):
            return False
        foreground = desktop.gui.GetForegroundWindow()
        return self.owns_foreground(foreground) or desktop._workspace_root(foreground) == self.owner

    def owns_foreground(self, foreground):
        if foreground == self.hwnd:
            return True
        if not foreground or self.window and self.window.shared:
            return False
        import win32process
        gui = self.app.desktop.gui
        return (gui.GetClassName(foreground) in ('PhotoshopGradientHandles', 'ImGui Platform') and
                gui.GetAncestor(foreground, 3) == self.hwnd and
                win32process.GetWindowThreadProcessId(foreground)[1] == self.process.pid)

    def require_focus(self):
        if not self.in_scope():
            raise RuntimeError('渐变窗口或原 Photoshop 工作区已离开前台')
        desktop = self.app.desktop
        if not self.owns_foreground(desktop.gui.GetForegroundWindow()):
            desktop.require_action_focus()

    def require_target(self, target):
        self.require_focus()
        if any(target.get(key) != value for key, value in self.target.items()):
            raise RuntimeError('渐变目标已改变，本次未修改')

    async def inspect_effect_target(self, desktop, epoch, owner, menu, target):
        def guard():
            desktop.require_action_focus()
            self.require_loading_menu(desktop, menu, owner, epoch)
            foreground = desktop.gui.GetForegroundWindow()
            if ((foreground != menu and desktop._workspace_root(foreground) != owner) or
                    not desktop.panel_context or desktop.panel_context.current.get('kind') != 'layers' or
                    desktop.preview_input_guard or self.app.bridge.busy or
                    effect_menu_target(desktop.menu_layer_context or {}) != target):
                raise RuntimeError('菜单或 Photoshop 工作区已改变')

        # The open menu supplies identity. Only the fixed-target UXP read can
        # confirm the current layer, its ancestors and its editable effect.
        await asyncio.to_thread(guard)
        result = await asyncio.to_thread(self.app.bridge.transport.call, 'inspect', effect_gradient_target=target,
                                         expected_session=target['session'], before_publish=guard)
        await asyncio.to_thread(guard)
        observed = result.get('effect_gradient', {})
        return observed, effect_gradient_base(observed, target)

    async def inspect_map_target(self, desktop, epoch, owner, menu, target):
        def guard():
            desktop.require_action_focus()
            if (not desktop.visible or (desktop.menu_epoch, desktop.target, desktop.hwnd) != (epoch, owner, menu) or
                    not desktop.panel_context or desktop.panel_context.current.get('kind') != 'layers' or
                    desktop.preview_input_guard or gradient_map.menu_target(desktop.menu_layer_context or {}) != target):
                raise RuntimeError('菜单或 Photoshop 工作区已改变')

        # An open menu keeps its verified identity after the status cache
        # expires. Use it only to bind this read, never to infer current locks.
        await asyncio.to_thread(guard)
        result = await asyncio.to_thread(self.app.bridge.transport.call, 'inspect', gradient_map_target=target,
                                         expected_session=target['session'], before_publish=guard)
        await asyncio.to_thread(guard)
        observed = result.get('gradient_map', {})
        return observed, gradient_map.snapshot(observed, target)

    async def open(self, args, *, effect=False, map_edit=False):
        app = self.app
        if (self.lock.locked() or self.process and self.process.returncode is None or
                self.reader and not self.reader.done() or self.task and not self.task.done() or
                app.desktop and getattr(app.desktop, 'shared_map_unresolved', lambda:False)() is True):
            raise RuntimeError('请先完成已打开的渐变窗口')
        async with self.lock:
            separate_fill = effect or map_edit
            if effect and map_edit:
                raise ValueError('渐变编辑类型无效')
            desktop = app.desktop
            epoch = args.get('menu_epoch')
            if (not desktop or type(epoch) is not int or not desktop.visible or epoch != desktop.menu_epoch or
                    not separate_fill and not desktop.color_editor_active):
                raise RuntimeError('请从当前图层菜单打开渐变')
            if separate_fill:
                owner, menu = desktop.target, desktop.hwnd
                if not menu or not owner:
                    raise RuntimeError('请从当前图层菜单打开渐变')
            await asyncio.to_thread(desktop.require_action_focus)
            snapshot = desktop.menu_layer_context or {}
            source = snapshot.get('shape_editor', {})
            request = args.get('params', {})
            if separate_fill:
                if request or not desktop.panel_context or desktop.panel_context.current.get('kind') != 'layers':
                    raise RuntimeError('请从 Photoshop 图层面板菜单打开渐变')
                if map_edit:
                    if (not gradient_map.trial_enabled() or
                            not UxpCapabilities.from_status(app.bridge._status_snapshot()).gradient_map_commit):
                        raise RuntimeError('当前选中的渐变映射调整层无法编辑')
                    frozen = gradient_map.menu_target(snapshot)
                else:
                    frozen = effect_menu_target(snapshot)
                request = {'channel':'fill','draft':None,'preview':False}
            if not isinstance(request, dict) or set(request) != {'channel','draft','preview'}:
                raise ValueError('渐变窗口入口参数不完整')
            channel = request['channel']
            if channel not in ('fill', 'stroke') or type(request['preview']) is not bool:
                raise ValueError('无效的渐变通道')
            paint = parameters(request['draft']) if request['draft'] is not None else None
            if not separate_fill and ((paint or source).get(channel, {}).get('kind') != 'gradient' or
                    paint and (paint.get('mask_batch') or paint['revision'] != source.get('revision'))):
                raise ValueError('Caps 渐变状态已改变，请重新打开')
            panel_hint = dict(desktop.panel_context.current)
            if not separate_fill:
                owner = desktop.target
            if request['preview']:
                current = getattr(app, '_mask_preview', None)
                task = getattr(app, '_mask_preview_task', None)
                if not paint or not current or current.epoch != epoch or not task or task.done():
                    raise RuntimeError('当前颜色预览已结束，请重新打开 Caps')
                await dispatch_preview(app, 'mask.preview.commit', {
                    'menu_epoch':epoch, 'params':paint, 'return_to_menu':True,
                })
                if await asyncio.shield(task) is not True:
                    raise RuntimeError('Caps 调整结果未确认，渐变编辑未打开')
            else:
                require_available(app)
                if paint:
                    result = await app.dispatch('action.execute', {
                        'name':'shape.paint', 'menu_epoch':epoch, 'params':paint, 'return_to_menu':True,
                    })
                    proof = json.loads(result.get('result', '{}'))
                    if proof.get('verified') is not True or proof.get('cancelled'):
                        raise RuntimeError('Caps 调整结果未确认，渐变编辑未打开')
            if (not desktop.visible or desktop.menu_epoch != epoch or desktop.target != owner or
                    not separate_fill and not desktop.color_editor_active or desktop.preview_input_guard):
                raise RuntimeError('菜单或 Photoshop 工作区已改变')
            await asyncio.to_thread(desktop.require_action_focus)
            require_available(app)
            if not desktop.visible or desktop.menu_epoch != epoch or desktop.target != owner:
                raise RuntimeError('菜单或 Photoshop 工作区已改变')
            async with app.operation_lock, AsyncExitStack() as windows:
                self.owner = owner
                status = app.bridge._status_snapshot()
                self.theme = status.get('ui_theme') or 'dark-gray'
                self.font = status.get('ui_font_size') or 'small'
                map_context = None
                use_shared = map_edit and getattr(desktop, 'shared_map_available', lambda:False)() is True
                if map_edit:
                    observed, map_context = await self.inspect_map_target(desktop, epoch, owner, menu, frozen)
                if not use_shared:
                    warmup = await windows.enter_async_context(self.warming_window(desktop, owner))
                    await self.show_loading(desktop, epoch, warmup)
                if map_edit:
                    target = frozen
                    base = parameters({'revision':map_context['revision'], 'fill':map_context['gradient'],
                                       'stroke':{'kind':'solid','enabled':False,'width':0,'rgb':[0,0,0]}})
                    baseline = json.dumps({'map':base['fill'],'history':map_context['history_id']}, sort_keys=True)
                    shape = {**observed,'baseline':baseline}
                elif effect:
                    target = frozen
                    observed, base = await self.inspect_effect_target(desktop, epoch, owner, menu, target)
                    baseline = json.dumps({'effect_gradient':base['fill'],'color':observed['color']},sort_keys=True)
                    shape = {**observed,'baseline':baseline}
                else:
                    result = await asyncio.to_thread(app.bridge.transport.call, 'inspect', shape_inspect=True, gradient_details=True)
                    target = result.get('gradient_target', {})
                    shape = result.get('shape_editor', {})
                    base = metadata(shape)
                    validate_target(target)
                    if (not base.get('available') or not shape.get('baseline') or
                        any(target.get(key) != snapshot.get(key) for key in ('session', 'document_id', 'layer_ids')) or
                        base[channel]['kind'] != 'gradient' or 'options' not in base[channel]):
                        raise RuntimeError('当前目标没有可编辑的渐变，或需要重新加载新版 UXP')
                if desktop.menu_epoch != epoch or desktop.target != owner:
                    raise RuntimeError('菜单或 Photoshop 工作区已改变')
                await asyncio.to_thread(desktop.require_action_focus)
                self.base = parameters({key: base[key] for key in ('revision', 'fill', 'stroke', 'mask') if key in base})
                self.baseline, self.revision = shape['baseline'], self.base['revision']
                self.refresh_revision = False
                await self.flush_draft()
                self.path = draft_path(app.runtime, target, shape)
                self.draft, saved_css = await asyncio.to_thread(load_draft, self.path, self.base, include_css_mode=True)
                if map_context:
                    gradient_map.gradient(self.draft['fill'])
                self.target, self.owner, self.panel_hint, self.channel = target, owner, panel_hint, channel
                self.effect_target = effect
                self.map_context = map_context
                if use_shared:
                    self.shared_map_generation += 1
                    self.map_generation = self.shared_map_generation
                else:
                    self.map_generation = secrets.randbelow(2**52 - 1) + 1 if map_context else None
                self.compared_preview = None
                self.compare_release_pending = False
                self.legacy_preview = base.get('preview_engine') == 'legacy-com'
                self.legacy_css_draft = self.legacy_preview and saved_css
                self.legacy_css_token = None
                self.live = base.get('live_preview') is True and not self.legacy_css_draft
                self.vector = base.get('vector') is True
                self.view = None
                self.initial_preview_attempted = False
                self.resume_preview_after_view = False
                self.cancel_requested = False
                self.overlay_tool = None
                self.tint = '' if map_edit else getattr(desktop,'settings',{}).get('gradient_layer_tint','')
                self.title = ' · '.join(str(shape.get(key, ''))[:256] for key in ('document_name', 'layer_name'))
                if effect:self.title += ' · 叠加渐变'
                if map_edit:self.title = '渐变映射' if not any(shape.get(k) for k in ('document_name','layer_name')) else self.title+' · 渐变映射'
                self.phase = 'editing'
                self.message = '已恢复上次草稿' if self.draft != self.base else ''
                try:
                    if use_shared:
                        await self.start_shared_window(desktop, epoch, menu)
                    else:
                        await self.start_window(desktop, epoch, warmup)
                except Exception:
                    self.phase = 'closed'
                    raise
                await asyncio.to_thread(desktop.hide_if_epoch, epoch, False)
        return {'message': '渐变编辑已打开'}

    async def save(self, value):
        if value == self.draft:return False
        self.draft = value
        self.draft_dirty = True
        if self.draft_timer:self.draft_timer.cancel()
        self.draft_timer = asyncio.get_running_loop().call_later(.3, self.schedule_flush)
        return True

    def schedule_flush(self):
        self.draft_timer = None
        async def persist():
            try:
                await self.flush_draft()
            except OSError as error:
                logging.exception('Could not save gradient draft')
                self.message = f'渐变草稿保存失败：{error}'
                await self.send_state()
        asyncio.create_task(persist())

    async def flush_draft(self):
        if self.draft_timer:
            self.draft_timer.cancel()
            self.draft_timer = None
        async with self.draft_lock:
            if self.draft_dirty:
                value, local_css = self.draft, self.legacy_css_draft
                stored = {**value, 'revision':LEGACY_CSS_DRAFT_REVISION} if local_css else value
                await asyncio.to_thread(write_draft, self.path, stored)
                if value is self.draft and local_css == self.legacy_css_draft:
                    self.draft_dirty = False

    async def refresh_restored_revision(self):
        if not self.refresh_revision:
            return
        self.require_focus()
        result = await asyncio.to_thread(self.app.bridge.transport.call, 'inspect',
                                         shape_inspect=True, gradient_details=True)
        self.require_focus()
        shape = result.get('shape_editor', {})
        target = result.get('gradient_target', {})
        if (target != self.target or not self.baseline or shape.get('baseline') != self.baseline or
                not shape.get('available')):
            raise RuntimeError('填充／描边或渐变目标已改变，请重新打开；草稿已保留')
        fresh = parameters({key: shape[key] for key in ('revision', 'fill', 'stroke', 'mask') if key in shape})
        if {**fresh, 'revision':self.base['revision']} != self.base:
            raise RuntimeError('填充／描边已改变，请重新打开；草稿已保留')
        # Rollback invalidates the host cache, not the editor's original draft identity.
        self.revision = fresh['revision']
        self.refresh_revision = False

    def check_window_draft(self, value):
        draft = checked_draft(self.base, value)
        if self.map_context:
            gradient_map.gradient(draft['fill'])
        return draft

    async def request(self, action, args, *, view_generation=None):
        async with self.lock:
            if view_generation is not None and (view_generation != self.view_generation or self.cancel_requested):
                return
            if self.map_context and (type(args.get('map_generation')) is not int or
                                     args['map_generation'] != self.map_generation):
                raise ValueError('渐变映射编辑会话已改变')
            allowed = ('editing', 'preview', 'error') if action == 'gradient.cancel' else ('editing', 'preview')
            if self.phase not in allowed:
                raise RuntimeError('渐变编辑已结束或正在确认')
            cancel = action == 'gradient.cancel'
            if cancel:
                self.cancel_requested = True
            value = self.check_window_draft(args.get('draft')) if not cancel or 'draft' in args else None
            acknowledge_css = not self.legacy_css_draft and 'legacy_css_token' in args
            if acknowledge_css:
                token = args['legacy_css_token']
                if not self.legacy_preview or type(token) is not str or token != self.legacy_css_token or value is None:
                    raise ValueError('CSS 渐变编辑状态已改变')
                if self.preview is not None:
                    raise RuntimeError('旧版 Photoshop 正在预览，请结束当前预览后再粘贴 CSS')
                self.legacy_css_draft = True
                self.legacy_css_token = None
                self.live = False
                self.draft_dirty = True
            if cancel:
                if value is not None:
                    await self.save(value)
                if self.preview:
                    self.phase = 'closing'
                    self.preview.cancel()
                else:
                    self.phase = 'closed'
                await self.flush_draft()
                return
            changed = await self.save(value)
            commit = action == 'gradient.apply'
            if commit or acknowledge_css or args.get('pointerReleased') or not self.in_scope():await self.flush_draft()
            if not self.in_scope() and not commit:
                self.message = '草稿已保存'
                return
            await asyncio.to_thread(self.require_focus)
            if self.preview:
                if (changed or commit) and not self.preview.update(
                        {**value, 'revision':self.revision or value['revision']}, commit=commit, immediate=True):
                    raise RuntimeError('上次渐变预览正在结束，草稿已保留')
                if commit:
                    self.phase = 'applying'
                elif self.legacy_preview and args.get('pointerReleased') is True:
                    self.preview.release_drag()
            elif value != self.base and (commit or self.live and (changed or not self.legacy_preview)):
                require_available(self.app)
                if self.live and self.view is None:
                    try:self.view = await self.read_view()
                    except Exception:self.view = None
                    require_available(self.app)
                    await asyncio.to_thread(self.require_focus)
                await self.app.operation_lock.acquire()
                try:
                    await self.refresh_restored_revision()
                except BaseException:
                    self.app.operation_lock.release()
                    raise
                value = {**value, 'revision':self.revision or value['revision']}
                if self.live:
                    preview = self.preview = MaskPreview(self.app.desktop.menu_epoch, value)
                    preview.gradient_overlay = self.legacy_preview
                    if self.legacy_preview and args.get('pointerReleased') is True:
                        preview.release_drag()
                    preview.owner_hwnd = self.owner
                    preview.panel_hint = self.panel_hint
                    if commit:
                        preview.update(value, commit=True)
                    self.phase = 'applying' if commit else 'preview'
                    self.app._mask_preview = self.app.desktop.mask_preview = preview
                    self.task = self.app._mask_preview_task = asyncio.create_task(self.run_live(preview))
                else:
                    self.phase = 'applying'
                    self.task = asyncio.create_task(self.apply_local(value))
            elif commit:
                await asyncio.to_thread(self.path.unlink, missing_ok=True)
                self.phase = 'closed'
            if not commit:
                if self.legacy_css_draft:
                    self.message = '本地草稿 · 应用后写入 Photoshop'
                else:
                    self.message = '正在编辑渐变' if self.draft_dirty else '草稿已保存'

    async def preview_progress(self, preview, progress):
        if preview is not self.preview or self.phase != 'preview' or preview.phase != 'preview':
            return
        frame = progress.get('frame')
        ready = progress.get('stage') == 'ready' and type(frame) is int and frame >= preview.seq
        message = '已更新 PS 画布' if ready else '正在更新 PS 画布…'
        if message != self.message:
            self.message = message
            await self.send_state()

    async def run_live(self, preview):
        await run_preview(self.app, preview, self.target, self)
        await self.send_state()

    async def apply_local(self, value):
        async def before_dispatch(target):
            await asyncio.to_thread(self.require_target, target)
        try:
            action = gradient_map.COMMAND if self.map_context else 'gradient.effect' if self.effect_target else 'shape.paint'
            await self.app.broadcast({'type': 'operation', 'busy': True, 'action': action})
            routing = {'frozen_target':self.target,'focus_guard':self.require_focus,'before_dispatch':before_dispatch}
            if self.map_context:
                payload = {'revision':self.map_context['revision'],'history_id':self.map_context['history_id'],
                           'baseline':self.base['fill'],'gradient':value['fill']}
                result = await self.app.bridge.execute_gradient_map(payload,**routing)
            elif self.effect_target:
                result = await self.app.bridge.execute_gradient_effect(value['revision'],value['fill'],**routing)
            else:
                result = await self.app.bridge.execute_shape(value,**routing)
            await self.finished(result)
        except Exception as error:
            await self.failed(error)
        finally:
            self.app.operation_lock.release()
            await self.send_state()
            await self.app.broadcast({'type': 'operation', 'busy': self.app.bridge.busy})

    async def finished(self, result):
        proof = json.loads(result.get('result', '{}'))
        if proof.get('verified') is not True:
            raise RuntimeError('渐变读回未确认，草稿已保留')
        if proof.get('cancelled'):
            if proof.get('rollback_verified') is not True:
                raise RuntimeError('原渐变恢复待核对，草稿已保留')
            self.finish_cancelled(restored=True)
        else:
            await asyncio.to_thread(self.path.unlink, missing_ok=True)
            self.phase = 'closed'

    def finish_cancelled(self, restored):
        if self.phase == 'preview' and self.hwnd:
            self.refresh_revision |= restored
            self.phase = 'editing'
            self.message = '已恢复 Photoshop 原渐变，草稿已保留' if restored else '草稿已保留'
        else:
            self.phase = 'closed'

    async def failed(self, error):
        self.phase = 'error'
        self.message = str(error)
        await self.flush_draft()

    async def close(self):
        await self.flush_draft()
        if self.standby:
            _, warmup = self.standby
            self.standby = None
            await asyncio.gather(warmup, return_exceptions=True)
            self.discard_window(warmup)
        if self.preview:
            self.phase = 'closing'
            self.preview.cancel()
        shared = self.window.shared if self.window else None
        if shared:
            try:
                await shared.request_close()
            except SharedMapTransportError:
                logging.warning('Shared Gradient Map close was not confirmed', exc_info=True)
        elif self.process and self.process.returncode is None:
            self.process.stdin.close()
        if self.task and not self.task.done():
            try:
                await asyncio.wait_for(asyncio.shield(self.task), 10)
            except asyncio.TimeoutError:
                pass  # The existing durable request continues to own the unresolved write.
