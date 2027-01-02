"""Production UXP execution using private local files; no COM write fallback."""
import asyncio
import copy
from contextlib import ExitStack
import json
import logging
import math
import os
from pathlib import Path
import secrets
import shutil
import time
import threading
from .photoshop_bridge import PhotoshopBridge, worker_deadline
from .com_worker import NativeDiagnostics, close_idle, prewarm
from .com_call import BoundScript, ComCall
from .capabilities import UxpCapabilities, compatible_executor as compatible, legacy_preview_available
from .commands import DOCUMENT_CREATIONS, PAINT_CLIPBOARD, SHAPE_TOOLS, validate_command
from .tasks import TaskCancelled
from .plugins import version
from .paths import file_stamp
from .process_integrity import photoshop_identity
from .plugin_data_watcher import PluginDataWatcher, group_receipt_thread
from .layer_context import unavailable,validate,fresh
from .wall_clock import wall_time_ms
from .uxp_recovery import (CLIPBOARD_ACTIONS, PendingUxp, arrangement_group_matches,
                           arrangement_mode, captured_target, checked_clipboard_reply)
from . import gradient_map_diagnostic

SMART_CLIPBOARD_VERSION = (0, 3, 179)
DIRECT_CLIPBOARD_VERSION = (0, 3, 212)
TAB_CHROME_VERSION = (0, 3, 272)
SMART_PASTE = 'clipboard.smartPaste'
READ_ONLY_PAINT_COPY = frozenset(('shape.copyFill','shape.copyStroke','shape.copyStrokeColor','shape.copyPaint'))
DIRECT_CAPS=frozenset(('selectAbove','selectBelow','extendAbove','extendBelow','copyStyle','pasteStyle','collapseGroups'))

def read_heartbeat(folder):
    """Read current metadata through UXP's brief in-place overwrite window.

    No cached heartbeat, request publication or mutation retry. Callers still
    validate the returned session/version/lease. Never wait on missing files
    or ordinary permission failures; seven 4ms gaps bound transient retries.
    """
    for attempt in range(8):
        try:return json.loads((folder/'probe-last.json').read_text('utf-8-sig'))
        except json.JSONDecodeError:
            if attempt==7:raise
        except PermissionError as error:
            if getattr(error,'winerror',None) not in (5,32) or attempt==7:raise
        time.sleep(.004)

class UxpRequestFailed(RuntimeError):
    """A matching terminal failure proves this original request has exited."""


class UxpResultUnknown(RuntimeError):
    result_unknown = True

def publish_request(temporary, destination):
    """Retry only failed atomic publication, never an accepted operation."""
    deadline=time.monotonic()+.25
    try:
        while True:
            try:
                os.replace(temporary,destination)
                break
            except PermissionError as error:
                if getattr(error,'winerror',None) not in (5,32) or time.monotonic()>=deadline:raise
                # UXP may still hold a read handle without Windows delete-share.
                time.sleep(.004)
    except OSError:
        if temporary.exists():temporary.unlink()
        raise
    # Advisory only. A lost/coalesced wake is covered by the plugin's slow
    # scan. Do not report publication failure once the rename has succeeded.
    if destination.name in ('menu-context-request.json','input-tool-request.json','layer-search-request.json'):
        try:
            (destination.parent/'observer-wake.txt').write_text(secrets.token_hex(8),'ascii')
        except OSError:
            pass

def _menu_shape_view(caps, paint):
    # The 266 executor can redraw single-layer RGB solids and vector masks
    # with the same authenticated filter. Keep pattern and batch paths separate.
    if (caps.executor or ()) < (0,3,266) or paint.get('mask_batch'):
        return False
    fill, stroke = paint.get('fill'), paint.get('stroke')
    return (isinstance(fill,dict) and isinstance(stroke,dict) and
            all(v.get('kind') in ('solid','none') and 'native' not in v for v in (fill,stroke)) and
            any(v.get('kind')=='solid' and isinstance(v.get('rgb'),list) for v in (fill,stroke)))


def gradient_view_candidate(heartbeat, preview, paint):
    """Only opt into the measured host, target and viewport envelope."""
    caps = UxpCapabilities.from_heartbeat(heartbeat)
    if ((getattr(preview, 'gradient_overlay', False) is not True and
         getattr(preview, 'menu_gradient_view', False) is not True) or paint.get('mask_batch')
            or not (any((paint.get(k) or {}).get('kind') == 'gradient' for k in ('fill','stroke')) or
                    getattr(preview,'menu_gradient_view',False) is True and
                    getattr(preview,'gradient_overlay',None) is False and
                    _menu_shape_view(caps,paint))
            or not caps.native_gradient_view):
        return False
    view = getattr(preview, 'gradient_view', None)
    extended = (caps.executor or ()) >= (0, 3, 308)
    if extended and view is None and getattr(preview, 'gradient_overlay', False) is True:
        return True
    view = view or {}
    matrix, doc = view.get('matrix', ()), view.get('document', ())
    if (not isinstance(matrix,(list,tuple)) or len(matrix)!=6 or
            not all(type(n) in (int,float) and math.isfinite(n) for n in matrix)):
        return False
    if extended:
        if (not isinstance(doc,(list,tuple)) or len(doc)!=2 or
                not all(type(n) in (int,float) and 0<n<=300000 and int(n)==n for n in doc)):
            return False
        a,b,c,d=matrix[:4]
        return a*d-b*c > 1e-8
    if (not isinstance(doc,(list,tuple)) or len(doc)!=2 or
            not all(type(n) in (int,float) and 0<n<=2560 and int(n)==n for n in doc)):
        return False
    large=max(doc)>2048
    if large and ((caps.executor or ())<(0,3,252) or doc[0]*doc[1]>2560*1920):
        return False
    a,b,c,d=matrix[:4]
    aligned = b == c == 0 and a == d and a in (.5,1,2)
    # A fresh native rotation may have a negative or zero diagonal. Only
    # accept orthogonal, equally scaled axes with the original handedness.
    rotated = ((caps.executor or ()) >= (0,3,232) and (b != 0 or a < 0) and
               abs(a-d)<1e-7 and abs(b+c)<1e-7 and .5-1e-7 <= math.hypot(a,b) <= 2+1e-7)
    # A fitted non-rotated document can have separately rounded X/Y
    # extents at any size. The executor also checks live zoom and DPI.
    fitted = (caps.executor or ()) >= (0,3,279) and b==c==0 and a>0
    if not rotated and (caps.executor or ()) >= (0,3,237) and (b or fitted or large and a>0 and c==0) and a*d-b*c>0 and abs(a*b+c*d)<1e-7:
        # PS rounds each rotated document extent in physical pixels. The
        # executor verifies the actual zoom and DPI before the first write.
        sx,sy=math.hypot(a,c),math.hypot(b,d)
        if .5<=min(sx,sy)<=max(sx,sy)<=(4 if large or fitted else 2) and abs(sx-sy)<=.005*min(sx,sy):
            rotated=all(int(n)==n and abs(n*2/k-round(n*2/k))<1e-5 for n,k in zip(doc,(sx,sy)))
    return aligned or rotated


def menu_gradient_view(transport, heartbeat, preview, target, paint):
    """Opt ordinary gradient edits into the same verified UXP redraw as the dock."""
    caps = UxpCapabilities.from_heartbeat(heartbeat)
    owner = getattr(preview, 'owner_hwnd', None)
    if (getattr(preview, 'gradient_overlay', None) is not False or not owner or
            not caps.native_gradient_view or (caps.executor or ()) < (0,3,265) or
            paint.get('mask_batch') or getattr(preview, 'effect_index', None) is not None or
            not (any((paint.get(k) or {}).get('kind') == 'gradient' for k in ('fill','stroke')) or
                 _menu_shape_view(caps,paint)) or
            ((caps.executor or ()) < (0,3,308) and not loaded_gradient_view(owner))):
        return False
    from .gradient_editor import checked_view
    from .uxp_management import photoshop_process_ids
    import win32process
    pid = win32process.GetWindowThreadProcessId(owner)[1]
    host = photoshop_identity(pid)
    if not host or photoshop_process_ids() != (pid,) or target['session'] != heartbeat.get('session'):
        raise RuntimeError('渐变预览目标已改变，未开始修改')
    response = transport.call('inspect', gradient_view_target=target, expected_session=target['session'], timeout=1.5)
    if (response.get('session') != target['session'] or photoshop_identity(pid) != host
            or photoshop_process_ids() != (pid,) or win32process.GetWindowThreadProcessId(owner)[1] != pid):
        raise RuntimeError('渐变预览会话已改变，未开始修改')
    preview.gradient_view = checked_view(response.get('gradient_view'))
    preview.menu_gradient_view = True
    if gradient_view_candidate(heartbeat, preview, paint):
        return True
    preview.menu_gradient_view = False
    return False


_gradient_module_hint = None


def loaded_gradient_view(owner):
    global _gradient_module_hint
    # Verify the actual loaded module once per editor transaction. Never use
    # the installer lock or the presence of an unloaded file as a capability.
    if os.name != 'nt' or type(owner) is not int or not owner:
        return False
    import win32api, win32process
    from pywintypes import error as WinError
    from .filter_install import REVISIONS, digest
    try:
        pid = win32process.GetWindowThreadProcessId(owner)[1]
        identity = photoshop_identity(pid)
        if not identity:
            return False
        handle = win32api.OpenProcess(0x410, False, pid)
        try:
            name = '151500px-TextFilterReply.8li'
            expected = Path(win32process.GetModuleFileNameEx(handle, 0)).parent / 'Plug-ins' / name
            # The executable path can be resolved through a junction while
            # the module list retains the spelling used at startup.
            # The hint only changes enumeration order. Re-read the module
            # list, path, file digest and process identity on every dispatch.
            modules = list(win32process.EnumProcessModules(handle))
            hint = _gradient_module_hint
            if hint and hint[0] == identity and hint[1] in modules:
                modules.remove(hint[1])
                modules.insert(0, hint[1])
            for module in modules:
                path = Path(win32process.GetModuleFileNameEx(handle, module))
                if path.name.lower() != name.lower() or not path.samefile(expected):
                    continue
                accepted = REVISIONS[name][-2:]
                if digest(name, expected.read_bytes()) not in accepted or photoshop_identity(pid) != identity:
                    return False
                _gradient_module_hint = identity, module
                return True
            return False
        finally:
            handle.Close()
    except (OSError, RuntimeError, ValueError, WinError):
        return False


def notify_sdk(heartbeat, signal):
    """Post a wake hint only. The authenticated request is still in PluginData."""
    if (os.name != 'nt' or heartbeat.get('photoshop_version') != '24.0.1'
            or signal not in ('!', '?') or os.environ.get('PX_MENU_DISABLE_SDK_WAKE') == '1'):
        return False
    challenge = heartbeat.get('sdk_wake')
    if type(challenge) is not int or not 0 < challenge <= 0x7fffffff:
        return False
    import win32gui, win32process
    # HWND_MESSAGE limits discovery to the private message-only window.
    hwnd = win32gui.FindWindowEx(-3, 0, '151500px.SDK.Wake.v1', None)
    if not hwnd or win32gui.GetClassName(hwnd) != '151500px.SDK.Wake.v1':
        return False
    pid = win32process.GetWindowThreadProcessId(hwnd)[1]
    if not photoshop_identity(pid):
        return False
    win32gui.PostMessage(hwnd, 0x8000 + 0x541, 1 if signal == '!' else 2, challenge)
    return True


def single_photoshop_identity():
    from .uxp_management import photoshop_process_ids
    try:
        pids=photoshop_process_ids()
    except OSError:
        return None
    return photoshop_identity(pids[0]) if len(pids)==1 else None


def live_plugin(heartbeat):
    if not isinstance(heartbeat,dict):return False
    if not compatible(heartbeat.get('probe_version')) or not 0<=wall_time_ms(time.time)-heartbeat.get('plugin_time_ms',0)<15000:
        return False
    return True


class _NoLivePlugin(RuntimeError):
    """Discovery returned no live heartbeat, distinct from an ambiguous host."""


class _PluginSessionChanged(RuntimeError):
    """The active session is known to differ from the original binding."""


class UxpTransport:
    wake_plugin = None

    def notify_plugin(self, heartbeat, signal):
        # Publication is already committed. A missing socket or a closed
        # event loop must never clear the journal or retry the operation.
        try:
            if not heartbeat.get('wake_channel') and notify_sdk(heartbeat, signal):
                return
            if self.wake_plugin:
                self.wake_plugin(heartbeat.get('wake_channel'), signal)
        except Exception:
            logging.debug('UXP wake unavailable, using file polling', exc_info=True)

    def __init__(self, config):
        from .layer_labels import LabelPalette
        self.label_palette = LabelPalette()
        self.config=Path(config)
        self.storage=Path(os.environ.get('APPDATA',str(Path.home()/'AppData/Roaming')))/'Adobe/UXP/PluginsStorage/PHSP'
        self.pending=PendingUxp(self.config.parent/'uxp-pending.json',self.storage)
        self.task_id=None
        self.task_history=None
        self.response_timeout=120
        self.terminal_timeout=15
        self.native_future=None
        self.native_diagnostics=None
        self._token_cache=None
        self._publication_cache=None
        self._publication_lock=threading.Lock()
        self._observation_lock=threading.Lock()
        self._observation_binding=None
        self._observation_until=0

    @property
    def folder(self):
        # Every operation publication still performs authoritative discovery.
        return self._discover()[0]

    def _plugin_folders(self):
        return self.storage.glob('*/External/com.15100px.menu.offline-probe/PluginData')

    def _discover(self, folders=None):
        candidates=[]
        for folder in self._plugin_folders() if folders is None else folders:
            try:
                heartbeat=read_heartbeat(folder)
                if live_plugin(heartbeat):candidates.append((folder,heartbeat))
            except (OSError,ValueError,TypeError):pass
        if len(candidates)>1:
            raise RuntimeError('检测到多个 Photoshop UXP 实例，请仅保留一个实例运行')
        if not candidates:
            raise _NoLivePlugin('UXP 未就绪，请确认 Photoshop 已启动且已加载本项目插件')
        return candidates[0]

    def observe(self):
        """Bound only background reads; never authorize an operation from cache."""
        with self._observation_lock:
            now=time.monotonic()
            if self._observation_binding is not None and now<self._observation_until:
                folder=self._observation_binding
                try:
                    heartbeat=read_heartbeat(folder)
                    age=wall_time_ms(time.time)-heartbeat.get('plugin_time_ms',0)
                    if not compatible(heartbeat.get('probe_version')) or not 0<=age<15000:
                        raise ValueError('Observation lease expired')
                    return folder,heartbeat
                except (OSError,ValueError,TypeError):
                    self._observation_binding=None
            folder,heartbeat=self._discover()
            self._observation_binding=folder
            self._observation_until=now+.5
            return folder,heartbeat

    def token(self):
        stamp=file_stamp(self.config)
        cached=self._token_cache
        if cached is None or cached[0]!=stamp:
            cached=stamp,json.loads(self.config.read_text('utf-8-sig'))['token']
            self._token_cache=cached
        return cached[1]

    def _publication(self):
        with self._publication_lock:
            cached=self._publication_cache
            # Check all UXP locations on every request. Only a unique path and
            # the exact original process can use the single under-lease read.
            # Extra locations (including older installs) require full discovery.
            folders=tuple(self._plugin_folders()) if cached else None
            if (cached and folders==(cached[1],)
                    and cached[1].is_dir() and photoshop_identity(cached[0][0])==cached[0]):
                return cached[1],None,cached[2]
            self._publication_cache=None
            host=single_photoshop_identity()
            try:
                folder,heartbeat=self._discover(folders)
            except _NoLivePlugin:
                # A heartbeat can be between file updates, or ahead of a
                # coarse Windows timer tick. Recheck only a previously bound
                # live process, before creating any command or journal.
                if not cached or host!=cached[0] or cached[1] not in folders:raise
                time.sleep(.004)
                folder,heartbeat=self._discover()
                if single_photoshop_identity()!=host:
                    raise RuntimeError('Photoshop 进程已改变；未发布请求')
                logging.info('UXP publication preflight refreshed after a missing heartbeat')
            session=heartbeat.get('session','')
            if cached and cached[0]==host and cached[1:]!=(folder,session):
                raise RuntimeError('Photoshop UXP 会话未就绪或已改变；未发布请求')
            started=session.split('-',1)[0] if isinstance(session,str) else ''
            if host and started.isdigit() and len(started)==13 and int(started)>=host[1]:
                self._publication_cache=host,folder,session
            return folder,heartbeat,None

    def _publication_heartbeat(self, folder, session):
        changed=False
        try:
            heartbeat=read_heartbeat(folder)
            if live_plugin(heartbeat):
                if session is None or heartbeat.get('session')==session:return heartbeat
                changed=True
        except (OSError,TypeError,ValueError):
            pass
        with self._publication_lock:
            if self._publication_cache and self._publication_cache[1:]==(folder,session):
                self._publication_cache=None
        if changed:raise _PluginSessionChanged('Photoshop UXP 会话已改变；未发布请求')
        raise RuntimeError('Photoshop UXP 会话未就绪或已改变；未发布请求')

    def menu_binding(self):
        folder,heartbeat,session=self._publication()
        if heartbeat is not None:
            return folder,heartbeat
        try:
            return folder,self._publication_heartbeat(folder,session)
        except _PluginSessionChanged:
            raise
        except RuntimeError:
            # Cached session/folder may have gone stale after idle or plugin reload; rediscover once.
            current,heartbeat,binding=self._publication()
            if heartbeat is None:heartbeat=self._publication_heartbeat(current,binding)
            if current==folder and session is not None and heartbeat.get('session')!=session:
                raise _PluginSessionChanged('Photoshop UXP 会话已改变；未发布请求')
            return current,heartbeat

    def call(self, operation, preview=None, native_preview=None, *, read_trace=None, timeout=None, expected_session=None, before_publish=None, **payload):
        import msvcrt
        trace_group=payload.get('command')=='collapseGroups'
        if trace_group:entered=time.perf_counter()
        if self.pending.value or self.pending.error:raise RuntimeError('上一项 UXP 结果待核对，未提交新请求')
        token=self.token()
        folder,heartbeat,cached_session=self._publication()
        with (folder/'transport.lock').open('a+b') as lease, ExitStack() as resources:
            # a+b appends even after seek(0). Initialize an empty lock only
            # once and always lock the same first byte.
            if not lease.tell():
                lease.write(b'0')
                lease.flush()
            lease.seek(0)
            try:msvcrt.locking(lease.fileno(),msvcrt.LK_NBLCK,1)
            except OSError:raise RuntimeError('UXP 正在执行其他请求，未排队') from None
            try:
                # Another local transport may have armed a diagnostic after this
                # application's in-memory PendingUxp instance was initialized.
                if self.pending.path.exists():raise RuntimeError('上一项 UXP 结果待核对，未提交新请求')
                # Read the cached session under the lease. A cold write also
                # rechecks the session after the initial discovery.
                if cached_session is not None or operation in ('set_label','new_document'):
                    session=cached_session if heartbeat is None else heartbeat.get('session')
                    heartbeat=self._publication_heartbeat(folder,session)
                identity=secrets.token_hex(16)
                modifying=operation in ('set_label','new_document')
                if ('layer_move' in payload or payload.get('command')=='layer.moveToTarget') and version(heartbeat.get('probe_version'))<(0,3,218):
                    raise RuntimeError('一次性剪切移动需要加载 UXP 0.3.218 或更新版本')
                if 'gradient_view_target' in payload and not UxpCapabilities.from_heartbeat(heartbeat).gradient_view:
                    raise RuntimeError('读取渐变画布需要正常重启PS加载UXP0.3.110')
                if payload.get('table_only') and version(heartbeat.get('probe_version'))<(0,3,161):
                    raise RuntimeError('画布表格需要加载 UXP 0.3.161')
                if (payload.get('new_text') or payload.get('text',{}).get('new_text')) and version(heartbeat.get('probe_version'))<(0,3,163):
                    raise RuntimeError('画布新建文字需要加载 UXP 0.3.163')
                if (payload.get('command')=='text.object' and 'breaks' in payload.get('text',{}) and
                        version(heartbeat.get('probe_version'))<(0,3,347)):
                    raise RuntimeError('原位拆分文字对象需要更新并重新加载 UXP 0.3.347 或更新版本')
                if (payload.get('arrangement_keys') or payload.get('command')=='layer.arrange' and
                        (payload.get('arrangement') or {}).get('params',{}).get('group_sources')) and version(heartbeat.get('probe_version'))<(0,3,368):
                    raise RuntimeError('请更新并重新加载 UXP 0.3.368 后再编辑阵列组，避免覆盖关键形状')
                if (payload.get('command')=='layer.arrange' and
                        (payload.get('arrangement') or {}).get('params',{}).get('mode')=='repeat' and
                        version(heartbeat.get('probe_version'))<(0,3,316)):
                    raise RuntimeError('两层续排需要正常重启 Photoshop 加载 UXP 0.3.316 或更新版本')
                if (payload.get('command')=='layer.arrange' and
                        any((payload.get('arrangement') or {}).get('params',{}).get(k) for k in ('handles','group_sources')) and
                        version(heartbeat.get('probe_version'))<(0,3,366)):
                    raise RuntimeError('阵列修改器与贝塞尔曲线需要重新加载 UXP 0.3.366 或更新版本')
                if (payload.get('command')=='layer.arrange' and
                        (payload.get('arrangement') or {}).get('params',{}).get('pins') and
                        version(heartbeat.get('probe_version'))<(0,3,365)):
                    raise RuntimeError('手动配对锚点需要加载 UXP 0.3.365 或更新版本')
                if (payload.get('command')=='layer.arrange' and
                        any((payload.get('arrangement') or {}).get('params',{}).get(k)
                            for k in ('fit','include_sources','smart_object')) and
                        version(heartbeat.get('probe_version'))<(0,3,364)):
                    raise RuntimeError('轮廓拟合与智能对象输出需要重新加载 UXP 0.3.364 或更新版本')
                if (payload.get('arrangement_inspect') or payload.get('command')=='layer.arrange') and version(heartbeat.get('probe_version'))<(0,3,313):
                    raise RuntimeError('混合与阵列需要正常重启 Photoshop 加载 UXP 0.3.313 或更新版本')
                if (payload.get('command')=='dimension.apply' and version(heartbeat.get('probe_version'))<(0,3,357)
                        and isinstance(payload.get('dimension'),dict)
                        and len(payload['dimension'].get('rendered') or ())>64):
                    raise RuntimeError('超过 64 条标注需要重启 Photoshop 加载 UXP 0.3.357 或更新版本')
                if (payload.get('command')=='dimension.apply' and version(heartbeat.get('probe_version'))<(0,3,328)
                        and isinstance(payload.get('dimension'),dict)
                        and any(isinstance(item,dict) and ('font_ps' in item or 'arrow_color' in item)
                                for item in payload['dimension'].get('rendered') or ())):
                    raise RuntimeError('请更新并重新加载 Photoshop 插件后再写入自定义字体或箭头颜色')
                if (payload.get('dimension_inspect') or payload.get('dimension_canvas') or payload.get('command')=='dimension.apply') and version(heartbeat.get('probe_version'))<(0,3,285):
                    raise RuntimeError('尺寸标注需要更新并重新加载 UXP 0.3.285')
                if (payload.get('text_inspect') or payload.get('command')=='text.replace') and version(heartbeat.get('probe_version'))<(0,3,58):
                    raise RuntimeError('文本工具需要正常重启PS加载UXP0.3.58')
                if payload.get('command')=='text.split' and version(heartbeat.get('probe_version'))<(0,3,59):
                    raise RuntimeError('文字拆分需要正常重启PS加载UXP0.3.59')
                if 'cells' in payload.get('text',{}) and version(heartbeat.get('probe_version'))<(0,3,120):raise RuntimeError('表格需要加载 UXP 0.3.120')
                if 'typography' in payload.get('text',{}) and version(heartbeat.get('probe_version'))<(0,3,118):
                    raise RuntimeError('文字排版需要正常重启PS加载UXP0.3.118')
                if 'typography_runs' in payload.get('text',{}) and version(heartbeat.get('probe_version'))<(0,3,136):
                    raise RuntimeError('多范围排版需要加载 UXP 0.3.136；未提交修改')
                if 'box_shift_x' in payload.get('text',{}) and version(heartbeat.get('probe_version'))<(0,3,137):
                    raise RuntimeError('拖动文字框左边缘需要加载 UXP 0.3.137')
                if 'range' in payload.get('text',{}).get('typography',{}) and version(heartbeat.get('probe_version'))<(0,3,119):
                    raise RuntimeError('局部排版需要正常重启PS加载UXP0.3.119')
                if {'startIndent','endIndent','firstLineIndent'}.intersection(payload.get('text',{}).get('typography',{})) and version(heartbeat.get('probe_version'))<(0,3,122):
                    raise RuntimeError('段落缩进需要正常重启 Photoshop 加载 UXP 0.3.122')
                if payload.get('command')=='text.object' and {'startIndent','endIndent','firstLineIndent'}.intersection(payload.get('text',{}).get('typography',{})) and version(heartbeat.get('probe_version'))<(0,3,123):
                    raise RuntimeError('矢量段落缩进需要正常重启 Photoshop 加载 UXP 0.3.123')
                fields=payload.get('text',{}).get('typography',{})
                if ({'align','baselineShift','horizontalScale','verticalScale'}.intersection(fields) or fields.get('leading')=='auto') and version(heartbeat.get('probe_version'))<(0,3,125):
                    raise RuntimeError('扩展排版选项需要正常重启 Photoshop 加载 UXP 0.3.125')
                if payload.get('command') in ('text.replace','text.split') and 'value' in payload.get('text',{}) and version(heartbeat.get('probe_version'))<(0,3,71):
                    raise RuntimeError('文字处理计划需要正常重启PS加载UXP0.3.71；未提交修改')
                if payload.get('command')=='text.replace' and 'list_xmp' in payload.get('text',{}) and version(heartbeat.get('probe_version'))<(0,3,81):
                    raise RuntimeError('列表保存需要正常重启PS加载UXP0.3.81；未提交修改')
                if 'list_layout' in payload.get('text',{}) and version(heartbeat.get('probe_version'))<(0,3,92):
                    raise RuntimeError('列表排版需要正常重启PS加载UXP0.3.92；未提交修改')
                if payload.get('text',{}).get('list_layout',{}).get('scoped') and heartbeat.get('scoped_text_lists') is not True:
                    raise RuntimeError('局部列表需要重新加载支持选区列表的 UXP 插件；未提交修改')
                if payload.get('command')=='text.split' and version(heartbeat.get('probe_version'))<(0,3,78):
                    raise RuntimeError('文字拆分修复需要正常重启PS加载UXP0.3.78；未提交修改')
                if payload.get('command')=='text.split' and version(heartbeat.get('probe_version'))<(0,3,80):
                    raise RuntimeError('文字基线修复需要正常重启PS加载UXP0.3.80；未提交修改')
                if payload.get('command') in (None,'label') and payload.get('color') in ('seafoam','indigo','magenta','fuchsia'):
                    capabilities=UxpCapabilities.from_heartbeat(heartbeat)
                    if not capabilities.extended_label_executor:raise RuntimeError('新增标签需要正常重启PS加载UXP0.3.79；未提交修改')
                    if not capabilities.extended_label_colors or len(self.label_palette.available({
                            'connected': True, 'label_session': heartbeat.get('session'),
                            'photoshop_version': heartbeat.get('photoshop_version'),
                            'extended_label_colors': True})) != 12:
                        raise RuntimeError('当前 Photoshop 色表未确认支持此标签颜色；未提交修改')
                if payload.get('command')=='layer.thumbnail':
                    raise RuntimeError('非静默缩略图已停用，未提交操作')
                if payload.get('command')=='layer.frame' and version(heartbeat.get('probe_version'))<(0,3,99):raise RuntimeError('F聚焦需要正常重启PS加载UXP0.3.99')
                if payload.get('command')=='gradient.restoreTool' and (
                        version(heartbeat.get('probe_version'))<(0,3,233) or
                        payload.get('target',{}).get('session')!=heartbeat.get('session')):
                    raise RuntimeError('渐变导航会话或插件版本已改变，未恢复工具')
                if payload.get('frame_solo') and version(heartbeat.get('probe_version'))<(0,3,114):raise RuntimeError('Shift+F 图层隔离需要加载 UXP 0.3.114 或更高版本')
                if payload.get('exit_isolation') and version(heartbeat.get('probe_version'))<(0,3,116):raise RuntimeError('点击退出隔离需要 UXP 0.3.116')
                if payload.get('prepare_tool') and version(heartbeat.get('probe_version'))<(0,3,264):
                    # Old plugins still restore the tool after a read.
                    payload.pop('prepare_tool')
                if payload.get('cancel_tool') and version(heartbeat.get('probe_version'))<(0,3,264):
                    raise RuntimeError('形状面板会话已改变，未切换工具')
                if ('tool_style' in payload or 'inspect_tool' in payload or 'cancel_tool' in payload or payload.get('command')=='tool.pen') and (
                        payload.get('command') not in SHAPE_TOOLS or
                        version(heartbeat.get('probe_version'))<(0,3,257) or
                        (payload.get('target') or {}).get('session')!=heartbeat.get('session')):
                    raise RuntimeError('形状工具设置需要当前 Photoshop 会话加载 UXP 0.3.257')
                if payload.get('command') in DOCUMENT_CREATIONS and (payload.get('target') or {}).get('layer_ids')==[] and (
                        version(heartbeat.get('probe_version'))<(0,3,265) or payload['target'].get('session')!=heartbeat.get('session')):
                    raise RuntimeError('未选择图层时，新建图层需要当前 Photoshop 会话加载 UXP 0.3.265')
                if payload.get('command') in SHAPE_TOOLS and (payload.get('target') or {}).get('layer_ids')==[] and (
                        version(heartbeat.get('probe_version'))<(0,3,263) or payload['target'].get('session')!=heartbeat.get('session')):
                    raise RuntimeError('未选择图层时，形状工具需要当前 Photoshop 会话加载 UXP 0.3.263')
                if payload.get('command') in SHAPE_TOOLS and version(heartbeat.get('probe_version'))<(0,3,107):
                    raise RuntimeError('形状工具需要更新并重启PS加载UXP0.3.107')
                if payload.get('command')=='layer.focus' and (version(heartbeat.get('probe_version'))<(0,3,57) or payload.get('target',{}).get('session')!=heartbeat.get('session')):
                    raise RuntimeError('搜索会话或UXP版本已改变，请重新搜索')
                if payload.get('stability_run') and version(heartbeat.get('probe_version'))<(0,3,47):
                    raise RuntimeError('自动稳定性测试需要实际加载 UXP 0.3.47')
                if modifying and version(heartbeat.get('probe_version'))<(0,3,8):
                    raise RuntimeError('请更新并重新加载 UXP 0.3.8，以支持结果核对；未提交修改')
                smart_paste = payload.get('command') == SMART_PASTE
                smart_copy = 'clipboard_smart_copy' in payload
                if expected_session is not None and expected_session!=heartbeat.get('session'):
                    raise TaskCancelled('剪贴板会话已改变，未提交操作')
                if smart_copy or smart_paste:
                    if version(heartbeat.get('probe_version')) < SMART_CLIPBOARD_VERSION:
                        raise TaskCancelled('剪贴板插件版本已改变，未提交操作')
                    if smart_copy and (operation != 'inspect' or not isinstance(expected_session,str) or
                            not expected_session or expected_session != heartbeat.get('session')):
                        raise TaskCancelled('剪贴板读取会话已改变，未提交操作')
                if smart_paste or 'capture_current' in payload:
                    if (operation!='set_label' or payload.get('capture_current') is not True or
                            not (smart_paste or payload.get('command') in DIRECT_CAPS) or 'target' in payload):
                        raise ValueError('Invalid direct Caps request')
                    if version(heartbeat.get('probe_version'))<(0,3,34) or payload.get('capture_session')!=heartbeat.get('session'):
                        raise RuntimeError('UXP 版本或会话已改变，未提交快捷键操作')
                if payload.get('command') in ('selectAbove','selectBelow','extendAbove','extendBelow') and version(heartbeat.get('probe_version'))<(0,3,16):
                    raise RuntimeError('请更新并重新加载 UXP 0.3.16，以支持单选与Shift多选；未提交操作')
                if payload.get('command') in ('moveDocumentTop','moveDocumentBottom') and version(heartbeat.get('probe_version'))<(0,3,64):
                    raise RuntimeError('文档级排序需要更新并重启PS加载UXP0.3.64')
                if payload.get('command')=='convertSmartObject' and version(heartbeat.get('probe_version'))<(0,3,18):
                    raise RuntimeError('请更新并重新加载 UXP 0.3.18，以支持转换智能对象；未提交操作')
                if payload.get('command')=='convertSmartObjectsIndividually' and version(heartbeat.get('probe_version'))<(0,3,65):
                    raise RuntimeError('逐层转换需要更新并重启PS加载UXP0.3.65；未提交操作')
                if payload.get('command')=='collapseGroups' and payload.get('capture_current') and version(heartbeat.get('probe_version'))<(0,3,288):
                    raise RuntimeError('折叠和展开组并恢复选层需要更新并重新加载 UXP 0.3.288')
                if payload.get('command')=='collapseGroups' and version(heartbeat.get('probe_version'))<(0,3,286):
                    raise RuntimeError('折叠所在组需要更新并重新加载 UXP 0.3.286')
                if payload.get('command')=='renameLayer' and version(heartbeat.get('probe_version'))<(0,3,215):
                    raise RuntimeError('重命名图层需要更新并重启PS加载UXP0.3.215；未提交操作')
                if payload.get('command') in PAINT_CLIPBOARD and version(heartbeat.get('probe_version'))<(0,3,154):
                    raise RuntimeError('请更新并重新加载 Photoshop 执行插件')
                if payload.get('command') in ('shape.copyPaint','shape.pastePaint') and version(heartbeat.get('probe_version'))<(0,3,41):
                    raise RuntimeError('复制／粘贴形状外观需要更新并加载UXP0.3.41；未提交操作')
                if payload.get('command')=='gradient.pasteLayers' and version(heartbeat.get('probe_version'))<(0,3,144):
                    raise RuntimeError('粘贴渐变需要更新并加载UXP0.3.144；未提交操作')
                if any('method' in payload.get('paint',{}).get(k,{}) for k in ('fill','stroke')) and version(heartbeat.get('probe_version'))<(0,3,42):
                    raise RuntimeError('感知渐变需要更新并加载UXP0.3.42；未提交操作')
                if payload.get('paint',{}).get('mask_batch') and version(heartbeat.get('probe_version'))<(0,3,35):
                    raise RuntimeError('批量羽化／密度需要更新并加载UXP0.3.35；未提交')
                if payload.get('command')=='shape.paint' and 'mask' in payload.get('paint',{}) and version(heartbeat.get('probe_version'))<(0,3,20):
                    raise RuntimeError('请更新并重新加载 UXP 0.3.20，以支持形状羽化／密度；未提交操作')
                if payload.get('command')=='shape.preview' and (preview is None or version(heartbeat.get('probe_version'))<(0,3,31)):
                    raise RuntimeError('请更新并重新加载 UXP 0.3.31，以支持颜色及蒙版实时预览；未提交操作')
                if 'effect_gradient_target' in payload and version(heartbeat.get('probe_version'))>=(0,3,244):
                    payload['effect_stack_v1']=True
                    if version(heartbeat.get('probe_version'))>=(0,3,247):
                        payload['effect_empty_v1']=True
                    if version(heartbeat.get('probe_version'))>=(0,3,250):
                        payload['effect_names_v1']=True
                if modifying and (getattr(preview,'overlay_names',False) or
                        any(isinstance(row,dict) and 'name' in row for row in payload.get('effect_gradient',{}).get('stack',[]))) and (
                        version(heartbeat.get('probe_version'))<(0,3,250) or
                        payload.get('target',{}).get('session')!=heartbeat.get('session')):
                    raise RuntimeError('命名渐变叠加需要同一会话的 UXP 0.3.250 或更高版本')
                if (payload.get('effect_stack_v1') or 'stack' in payload.get('effect_gradient',{})) and modifying and (
                        version(heartbeat.get('probe_version'))<(0,3,244) or
                        payload.get('target',{}).get('session')!=heartbeat.get('session')):
                    raise RuntimeError('增删和修改渐变叠加需要同一会话的 UXP 0.3.244 或更高版本')
                if modifying and (payload.get('effect_gradient',{}).get('stack')==[] or
                        getattr(preview,'creating_overlay',False) or getattr(preview,'can_clear_overlays',False)) and (
                        version(heartbeat.get('probe_version'))<(0,3,247) or
                        payload.get('target',{}).get('session')!=heartbeat.get('session')):
                    raise RuntimeError('创建或清空渐变叠加需要同一会话的 UXP 0.3.247 或更高版本')
                if (payload.get('reorder') or 'order' in payload.get('effect_gradient',{})) and (
                        version(heartbeat.get('probe_version'))<(0,3,240) or
                        payload.get('target',{}).get('session')!=heartbeat.get('session')):
                    raise RuntimeError('渐变叠加重排需要同一会话的 UXP 0.3.240 或更高版本')
                if (payload.get('multi_edit') or 'changes' in payload.get('effect_gradient',{})) and (
                        version(heartbeat.get('probe_version'))<(0,3,236) or
                        payload.get('target',{}).get('session')!=heartbeat.get('session')):
                    raise RuntimeError('多条渐变叠加需要同一会话的 UXP 0.3.236 或更高版本')
                redraw_effect=False
                if 'effect_index' in payload:
                    redraw_effect=(payload.get('gradient_view_v1') is not True and
                                   UxpCapabilities.from_heartbeat(heartbeat).redraw_document and
                                   version(heartbeat.get('probe_version'))>=(0,3,271))
                    if ((payload.get('gradient_view_v1') is not True and not redraw_effect) or
                            version(heartbeat.get('probe_version'))<(0,3,221) or not payload['paint']['revision'].startswith('effect-')):
                        raise RuntimeError('叠加渐变预览协议不匹配')
                if payload.get('gradient_view_v1') is True:
                    if (payload.get('command')!='shape.preview' or not gradient_view_candidate(heartbeat,preview,payload['paint'])
                            or getattr(preview,'prepared',False) is True and version(heartbeat.get('probe_version'))<(0,3,227)
                            or (payload.get('gradient_view_pulse_v1') is True or payload.get('gradient_view_extended_v1') is True)
                               and version(heartbeat.get('probe_version'))<(0,3,308)
                            or payload.get('target',{}).get('session') != heartbeat.get('session')):
                        raise RuntimeError('渐变预览会话已改变，未提交修改')
                elif payload.get('command')=='shape.preview' and not UxpCapabilities.from_heartbeat(heartbeat).redraw_document:
                    raise RuntimeError('当前会话缺少可用的画布重绘接口，无法实时预览，已保留本地草稿；未提交修改')
                if (payload.get('command')=='text.proof' or 'proof_history' in payload) and version(heartbeat.get('probe_version'))<(0,3,121):
                    raise RuntimeError('草稿画布需要 UXP 0.3.121')
                if 'proof_scale' in payload and version(heartbeat.get('probe_version'))<(0,3,126):
                    raise RuntimeError('高清草稿需要 UXP 0.3.126')
                if 'proof_isolated' in payload and version(heartbeat.get('probe_version'))<(0,3,128):
                    raise RuntimeError('独立背景预览需要 UXP 0.3.128')
                text_object=payload.get('command')=='text.object'
                if ('box_size' in payload.get('text',{}) or text_object and 'list_layout' in payload.get('text',{})) and version(heartbeat.get('probe_version'))<(0,3,135):
                    raise RuntimeError('文字框尺寸和矢量列表需要加载 UXP 0.3.135')
                if text_object and 'plain_conversion' in payload.get('text',{}) and version(heartbeat.get('probe_version'))<(0,3,262):
                    raise RuntimeError('转为普通文字层需要加载 UXP 0.3.262')
                if text_object and ('object_proof' in payload or 'proof_history' in payload) and version(heartbeat.get('probe_version'))<(0,3,127):
                    raise RuntimeError('矢量草稿需要 UXP 0.3.127')
                if text_object and (native_preview is None or version(heartbeat.get('probe_version'))<(0,3,100)):
                    raise RuntimeError('智能文字对象需要正常重启PS加载UXP0.3.100；未提交操作')
                legacy=payload.get('command')=='shape.legacy.preview' or text_object
                if legacy and not text_object and (preview is None or native_preview is None or not legacy_preview_available(heartbeat)):
                    raise RuntimeError('旧版独立预览能力未就绪；未提交修改')
                # A solid preview may switch to gradient within this transaction.
                # Reject old executors before binding or publishing any request.
                if payload.get('command') in ('shape.paint','shape.preview','shape.legacy.preview') and not payload.get('paint',{}).get('mask_batch') and version(heartbeat.get('probe_version'))<(0,3,42):
                    raise RuntimeError('颜色编辑需要更新并加载UXP0.3.42，以支持预览中切换感知渐变；未提交操作')
                if preview is not None and version(heartbeat.get('probe_version'))<(0,3,43):
                    raise RuntimeError('实时预览需要更新并加载UXP0.3.43，以核验脚本退出并恢复PS原生操作；未提交操作')
                if preview is not None and getattr(preview,'trace',False):payload['preview_trace']=True
                request={**payload,'id':identity,'token':token,'session':heartbeat.get('session'),'operation':operation,'expires_at_ms':int(time.time()*1000)+5000}
                map_diagnostic=payload.get('command')==gradient_map_diagnostic.COMMAND or 'gradient_map_write' in payload
                if map_diagnostic:
                    gradient_map_diagnostic.request_record(request)
                    if (self.task_history is not None or not expected_session or
                            version(heartbeat.get('probe_version'))<gradient_map_diagnostic.MIN_UXP):
                        raise ValueError('Gradient Map diagnostic needs an isolated .196 transport and explicit session')
                text_read=(operation=='inspect' and payload.get('text_inspect') is True and payload.get('text_fast') is True
                           and version(heartbeat.get('probe_version'))>=(0,3,138))
                response_path=folder/('text-read-'+identity+'-response.json' if text_read else 'probe-response.json')
                text_request=folder/('text-read-'+identity+'-request.json') if text_read else None
                if text_read:request['text_read_receipt']=True
                # Keep the existing private receipt names on the wire.
                canvas_read=operation=='inspect' and (
                    bool(payload.get('dimension_canvas')) and version(heartbeat.get('probe_version'))>=(0,3,325) or
                    bool(payload.get('text_canvas')) and version(heartbeat.get('probe_version'))>=(0,3,327))
                if canvas_read:
                    request['dimension_receipt']=True
                    canvas_started=folder/('dimension-'+identity+'-started.json')
                    response_path=folder/('dimension-'+identity+'-response.json')
                    canvas_stage='dispatch'
                    def canvas_identity(value):
                        return (isinstance(value,dict) and value.get('schema')==1 and
                                value.get('probe_version')==heartbeat.get('probe_version') and
                                all(value.get(k)==request[k] for k in ('id','session','operation')))
                external_text=(payload.get('command') in ('text.proof','text.replace') and version(heartbeat.get('probe_version'))>=(0,3,121) or
                               payload.get('command')=='text.split' and version(heartbeat.get('probe_version'))>=(0,3,157) or
                               payload.get('command')=='dimension.apply' and version(heartbeat.get('probe_version'))>=(0,3,285))
                if external_text and (payload.get('command')=='dimension.apply' or len(json.dumps(request).encode())>4000):
                    request['external_text']=True
                input_path=None
                if text_object or request.get('external_text'):
                    from .settings import atomic_json
                    payload_key='dimension' if payload.get('command')=='dimension.apply' else 'text'
                    params=request.pop(payload_key);request[payload_key]={'revision':params['revision']}
                    data={**{k:request[k] for k in ('id','session','operation','token')},'params':params}
                    if len(json.dumps(data,ensure_ascii=False).encode('utf-8'))>2097152:raise ValueError('文字对象参数超出上限')
                    input_path=folder/('text-object-input-'+identity+'.json')
                if payload.get('command') in ('gradient.effect','shape.paint','shape.preview','shape.legacy.preview'):
                    from .mask_preview import overlay_bytes
                    request.pop('effect_progress_v1',None)
                    # A modern overlay has no view/navigation consumer for the
                    # separate frame file. Negotiate against the live session,
                    # without displacing a paint that fits the original limit.
                    if (redraw_effect and operation=='set_label' and payload.get('command')=='shape.preview'
                            and preview is not None and not request.get('preview_trace')
                            and version(heartbeat.get('probe_version'))>=(0,3,339)
                            and payload.get('target',{}).get('session')==heartbeat.get('session')):
                        request['effect_progress_v1']=True
                    encoded=overlay_bytes(request)
                    if len(encoded)>16384 and request.pop('effect_progress_v1',False):
                        encoded=overlay_bytes(request)
                else:
                    encoded=json.dumps(request,ensure_ascii=False).encode('utf-8')
                limit=16384 if (operation=='set_label' and payload.get('command')=='gradient.pasteLayers' and
                                version(heartbeat.get('probe_version'))>=(0,3,145)) else 4096
                if payload.get('command')=='gradient.effect':limit=16384
                if payload.get('command')=='layer.arrange':limit=65536
                if (payload.get('command') in ('shape.paint','shape.preview','shape.legacy.preview') and
                        version(heartbeat.get('probe_version'))>=(0,3,308)):limit=16384
                if 'layer_move' in payload or payload.get('command')=='layer.moveToTarget':limit=32768
                if len(encoded)>limit:raise ValueError('UXP 请求超出本地协议长度，未提交操作')
                temporary=folder/(identity+'.tmp')
                task_deadline=worker_deadline.get()
                if task_deadline is not None and time.monotonic() >= task_deadline:
                    raise RuntimeError('Photoshop 等待已过期，未提交请求')
                if before_publish:before_publish()
                if trace_group:prepared=time.perf_counter()
                if modifying:
                    task=None
                    if self.task_history is not None:
                        self.task_history.check_persistence()
                        task=self.task_history.get(self.task_id)
                    self.pending.begin(request,folder,self.task_id,task=task,
                        require_effect_exit=request.get('command')=='gradient.effect' and version(heartbeat.get('probe_version'))>=(0,3,261))
                if trace_group:journaled=time.perf_counter()
                native_exit={'returned':False}
                if preview is not None:
                    def execution_check():
                        current=self.pending.value
                        return bool(current and all(current.get(k)==request[k] for k in ('id','session','operation'))
                                    and self.pending.execution_has_exited(native_exit['returned']))
                    preview.execution_check=execution_check
                try:
                    if modifying and before_publish:before_publish()
                    if map_diagnostic:
                        from .settings import atomic_json
                        # Publish only after PendingUxp.begin has fsynced and
                        # installed this request's original recovered identity.
                        permit=gradient_map_diagnostic.permit(request,self.pending.value)
                        atomic_json(folder/('gradient-map-write-'+identity+'-permit.json'),permit)
                    if input_path is not None:atomic_json(input_path,data)
                    if preview is not None:preview.bind(folder,request)
                    if text_request is not None:
                        from .settings import atomic_json
                        atomic_json(text_request,request)
                    temporary.write_bytes(encoded)
                    if modifying and self.task_history is not None:self.task_history.check_persistence()
                    # Arm after staging to avoid consuming our own temporary
                    # file events, but before a reply can possibly arrive.
                    changes=resources.enter_context(PluginDataWatcher(folder))
                    publish_request(temporary,folder/'probe-request.json')
                except Exception:
                    if modifying:self.pending.clear()
                    if temporary.exists():temporary.unlink()
                    if input_path is not None:input_path.unlink(missing_ok=True)
                    if text_request is not None:text_request.unlink(missing_ok=True)
                    raise
                if trace_group:
                    published=time.perf_counter()
                    signals=timeouts=0
                    max_wait=max_read=0.
                    scheduled=resources.enter_context(group_receipt_thread()) if payload.get('capture_current') is True else False
                self.notify_plugin(heartbeat,'!')
                interactive=operation=='set_label' and (payload.get('command') in ('editStyle','renameLayer','shape.preview','shape.legacy.preview') or payload.get('command')=='layer.frame' and payload.get('frame_preview') is True)
                started=time.monotonic()
                response_limit=self.response_timeout
                if (payload.get('command')=='dimension.apply' and isinstance(payload.get('dimension'),dict)
                        and len(payload['dimension'].get('rendered') or ())>64):
                    response_limit=PhotoshopBridge.large_dimension_timeout
                response_timeout=response_limit if timeout is None else min(timeout,response_limit)
                deadline=None if interactive else started+(min(response_timeout,30) if text_read else response_timeout)
                if task_deadline is not None:
                    deadline=min(task_deadline,deadline) if deadline is not None else task_deadline
                if text_read and read_trace:
                    logging.info('Typeset epoch=%s request=%s UXP request=%s stage=published',*read_trace,identity)
                checked=0;native_started=False;native_error_at=None;native_wait=None
                monitor=None
                if legacy:
                    worker=native_preview.call.worker if isinstance(native_preview,BoundScript) else None
                    monitor=self.native_diagnostics=NativeDiagnostics(identity,worker)
                while deadline is None or time.monotonic()<deadline:
                    if canvas_read and canvas_stage=='dispatch':
                        try:
                            ack=json.loads(canvas_started.read_text('utf-8-sig'))
                        except (FileNotFoundError,PermissionError,json.JSONDecodeError):
                            ack=None
                        if ack is not None:
                            if not canvas_identity(ack) or ack.get('phase')!='started' or type(ack.get('readonly')) is not bool:
                                raise UxpResultUnknown('画布背景开始回执身份不符，未重发')
                            canvas_stage='pixels' if ack['readonly'] else 'modal'
                            # A temporary duplicate or group visibility change may
                            # need restoration. Never shorten an active modal wait.
                            if ack['readonly']:deadline=min(deadline,time.monotonic()+12)
                        elif time.monotonic()-started>=8 and not response_path.exists() and not canvas_started.exists():
                            # Request lifetime is five seconds. The plugin must
                            # publish its start record and check expiry before use.
                            break
                    try:
                        if trace_group:reading=time.perf_counter()
                        response=self.pending.read_result(allow_unknown=True) if modifying else json.loads(response_path.read_text('utf-8-sig'))
                        if trace_group:max_read=max(max_read,time.perf_counter()-reading)
                        if response is not None and response.get('id')==identity and (native_wait is None or native_wait.done()):
                            if operation=='inspect' and (canvas_read or 'dimension_inspect' in payload or 'dimension_canvas' in payload) and (
                                    response.get('schema')!=1 or response.get('session')!=request['session'] or
                                    response.get('operation')!='inspect' or response.get('phase') not in ('completed','failed')):
                                raise RuntimeError('画布读取回执身份不符')
                            if smart_copy and (response.get('schema')!=1 or
                                    any(response.get(key)!=request[key] for key in ('session','operation'))):
                                raise UxpRequestFailed('剪贴板读取回执身份不符')
                            if canvas_read:
                                if not canvas_identity(response):
                                    raise UxpResultUnknown('画布背景回执身份不符，未重发')
                                trace=response.get('timings_ms')
                                metrics={k:trace[k] for k in ('dispatch_age_ms','operation_ms')
                                         if isinstance(trace,dict) and type(trace.get(k)) is int}
                                logging.info('%s canvas id=%s stage=%s outcome=%s elapsed_ms=%d metrics=%s',
                                             'Dimension' if payload.get('dimension_canvas') else 'Text',
                                             identity,canvas_stage,response['phase'],(time.monotonic()-started)*1000,metrics)
                                if not response.get('result_unknown'):
                                    for path in (response_path,canvas_started):
                                        try:path.unlink(missing_ok=True)
                                        except OSError:logging.warning('Could not clean canvas receipt id=%s',identity)
                            if text_read:
                                if response.get('schema')!=1 or any(response.get(k)!=request[k] for k in ('session','operation')) or response.get('phase') not in ('completed','failed'):
                                    raise UxpResultUnknown('文字读取回执身份或状态不符，已保留原读取记录')
                                raw_trace=response.get('text_trace')
                                trace={key:raw_trace[key] for key in ('target_ms','descriptor_ms','source_width','source_height','characters')
                                       if isinstance(raw_trace,dict) and type(raw_trace.get(key)) is int and 0<=raw_trace[key]<=1000000}
                                logging.info('Typeset UXP request=%s stage=receipt elapsed_ms=%d outcome=%s metrics=%s',
                                             identity,(time.monotonic()-started)*1000,response['phase'],trace)
                                # Independent files only belong to this read.
                                for path in (response_path,text_request):
                                    try:path.unlink(missing_ok=True)
                                    except OSError:logging.warning('Could not clean completed text read request=%s',identity)
                            if preview is not None:getattr(preview,'execution_finished',preview.execution_check)()
                            if response.get('result_unknown'):raise UxpResultUnknown(response.get('error','操作结果未知，请检查 Photoshop'))
                            if response.get('phase')!='completed':
                                if response.get('phase')=='failed' and all(response.get(k)==request[k] for k in ('id','session','operation')):
                                    raise UxpRequestFailed(response.get('error','UXP failed'))
                                raise RuntimeError(response.get('error','UXP failed'))
                            if trace_group:
                                logging.info('Group IPC id=%s preflight_ms=%.2f journal_ms=%.2f publish_ms=%.2f receipt_ms=%.2f signals=%d timeouts=%d scheduled=%d max_wait_ms=%.2f max_read_ms=%.2f',
                                    identity,(prepared-entered)*1000,(journaled-prepared)*1000,(published-journaled)*1000,
                                    (time.perf_counter()-published)*1000,signals,timeouts,scheduled,max_wait*1000,max_read*1000)
                            return response
                    except (FileNotFoundError,PermissionError,json.JSONDecodeError):pass
                    if legacy and not native_started:
                        ready=None
                        try:
                            ready_path=folder/('legacy-prepared-'+identity+'.json')
                            if ready_path.stat().st_size<=(2097152 if text_object else 1048576 if payload.get('paint',{}).get('mask_batch') else 65536):ready=json.loads(ready_path.read_text('utf-8-sig'))
                        except (OSError,ValueError):pass
                        if isinstance(ready,dict) and ready.get('phase')=='prepared' and ready.get('schema')==1 and all(ready.get(k)==request[k] for k in ('id','session','operation','token')):
                            native_started=True  # A COM error never permits invoking this again.
                            monitor.phase='running'
                            def record(native_value):
                                # This also runs after a wait has timed out. Only a
                                # matching actual return can publish the exit proof.
                                from .legacy_preview import exit_proof,publish_exit
                                proof=exit_proof(request,native_value)
                                native_exit['returned']=True
                                try:
                                    publish_exit(folder,proof)
                                    monitor.phase='verify'
                                except OSError:
                                    monitor.phase='disk'
                                    raise
                                finally:
                                    if preview is not None:getattr(preview,'execution_finished',preview.execution_check)()
                            try:
                                if isinstance(native_preview,BoundScript):
                                    native_wait=self.native_future=native_preview.start(folder,request,ready,record)
                                else:
                                    record(native_preview(folder,request,ready))
                            except Exception as exc:
                                monitor.failed(exc)
                                logging.warning('Legacy Photoshop call or exit receipt failed for %s: %s',identity,type(exc).__name__)
                                native_error_at=time.monotonic()
                            continue
                    if native_wait is not None and native_wait.done():
                        if native_wait.exception() is not None:
                            error=native_wait.exception()
                            monitor.failed(error)
                            from .legacy_preview import UnconfirmedNativeReturn
                            logging.warning('Legacy Photoshop call failed for %s: %s',identity,
                                            str(error) if isinstance(error,UnconfirmedNativeReturn) else type(error).__name__)
                            native_error_at=time.monotonic()
                        native_wait=None
                        continue
                    # Keep a live interactive edit open indefinitely. Only bound
                    # preparation and a requested end, never an idle user.
                    terminal=getattr(preview,'terminal_requested_at',None)
                    if (monitor and monitor.phase=='running' and isinstance(terminal,(float,int))
                            and time.perf_counter()-terminal>2):
                        monitor.phase='wait-return'
                    if ((isinstance(terminal,(float,int)) and time.perf_counter()-terminal>self.terminal_timeout)
                            or (legacy and not native_started and time.monotonic()-started>self.terminal_timeout)):
                        if monitor:
                            logging.warning('Native timeout request=%s %s',identity,monitor.snapshot({'request_id':identity}))
                        raise UxpResultUnknown('等待 Photoshop 结束预览超时，保留原请求核对，不重发')
                    if native_error_at is not None and time.monotonic()-native_error_at>5:
                        raise UxpResultUnknown(monitor.reasons[monitor.phase]+'，不重发')
                    if interactive and time.monotonic()-checked>=1:
                        checked=time.monotonic()
                        from .uxp_management import photoshop_running
                        operation_name='预览' if payload.get('command') in ('shape.preview','shape.legacy.preview') else '样式'
                        if not photoshop_running():raise UxpResultUnknown('Photoshop已退出，'+operation_name+'结果待核对；不重发')
                        try:
                            current=json.loads((folder/'probe-last.json').read_text('utf-8-sig'))
                            if current.get('session')!=request['session']:raise UxpResultUnknown('PS会话已改变，'+operation_name+'结果待核对；不重发')
                        except (OSError,ValueError):pass
                    # Only the direct group path has no preview/terminal work
                    # between notices. Failed Win32 watches fall back to 25 ms.
                    interval=.064 if trace_group and changes.notifications_active else .025
                    remaining=interval if deadline is None else max(0,deadline-time.monotonic())
                    if trace_group:waiting=time.perf_counter()
                    signalled=changes.wait(min(interval,remaining))
                    if trace_group:
                        max_wait=max(max_wait,time.perf_counter()-waiting)
                        if signalled:signals+=1
                        else:timeouts+=1
                if canvas_read:
                    from .settings import atomic_json
                    atomic_json(folder/('dimension-'+identity+'-unknown.json'),{
                        'request':{k:v for k,v in request.items() if k!='token'},'phase':'unknown',
                        'stage':canvas_stage,'elapsed_ms':round((time.monotonic()-started)*1000)})
                    logging.warning('Canvas id=%s stage=%s outcome=unknown',identity,canvas_stage)
                    raise UxpResultUnknown('画布背景未获回执，已保留原请求，未重发')
                if text_read:
                    from .settings import atomic_json
                    atomic_json(folder/('text-read-'+identity+'-unknown.json'),{
                        'id':identity,'session':request['session'],'operation':operation,'phase':'unknown',
                        'elapsed_ms':round((time.monotonic()-started)*1000)})
                    logging.info('Typeset UXP request=%s stage=receipt outcome=unknown elapsed_ms=%d',identity,(time.monotonic()-started)*1000)
                    raise UxpResultUnknown('Photoshop 正文和样式读取未获回执，已保留原读取记录')
                if operation=='inspect' and payload.get('dimension_inspect') is True:
                    logging.warning('Dimension inspect id=%s outcome=unknown elapsed_ms=%d',identity,(time.monotonic()-started)*1000)
                    raise UxpResultUnknown('尺寸标注读取未获回执，未重发，请检查 Photoshop 是否仍在忙碌')
                if smart_copy:raise RuntimeError('复制未获回执，未重发；请核对剪贴板')
                raise UxpResultUnknown('UXP 回应超时，结果待核对；已阻止新操作，不自动重发')
            finally:
                lease.seek(0);msvcrt.locking(lease.fileno(),msvcrt.LK_UNLCK,1)

class UxpBridge(PhotoshopBridge):
    prewarm_com = False

    def _observe_transport(self):
        if isinstance(self.transport,UxpTransport):
            folder,heartbeat=self.transport.observe()
            self._clipboard_protocol_hint=(time.monotonic(),version(heartbeat['probe_version']),heartbeat.get('session'))
            return folder,heartbeat
        folder=self.transport.folder
        return folder,read_heartbeat(folder)

    def _status(self):
        # Avoid status DoJavaScript calls that may reset Photoshop's tool cursor
        # even for a read-only script. Observe the UXP heartbeat instead.
        # A lost plugin must not add COM work to a potentially blocked host.
        # Process presence is enough to distinguish "start PS" from "wait for
        # UXP"; unknown document/selection data stays unavailable.
        try:
            _,heartbeat=self._observe_transport()
            if self.prewarm_com and not self.closed and legacy_preview_available(heartbeat):
                self.prewarm_com=False
                prewarm()
            theme=heartbeat.get('ui_theme');font=heartbeat.get('ui_font_size')
            if theme in ('light','light-gray','dark-gray','dark'):self.ui_theme=theme
            if font in ('small','medium','large'):self.ui_font_size=font
            name=heartbeat.get('document_name')
            return {'connected':True,'ui_theme':self.ui_theme,'ui_font_size':self.ui_font_size,
                'document':name if isinstance(name,str) else None,'message':'已连接 Photoshop'}
        except (OSError,ValueError,RuntimeError):
            try:
                from .uxp_management import photoshop_running
                running=photoshop_running()
                return {'connected':running,'ui_theme':self.ui_theme,'ui_font_size':self.ui_font_size,
                    'document':None,'message':'Photoshop 已运行，等待 UXP 恢复连接' if running else '请先启动 Photoshop'}
            except Exception:
                return {'connected':False,'ui_theme':self.ui_theme,'ui_font_size':self.ui_font_size,
                    'document':None,'message':'请先启动 Photoshop'}

    def __init__(self, task_history=None, config=None):
        super().__init__(task_history)
        self.tasks.channel='uxp-local-files'
        self.execution_guard=None
        self.document_guard=None
        self.transport=UxpTransport(config or Path(task_history).parent/'uxp-config.json')
        if self.tasks.path:self.transport.task_history=self.tasks
        self.layer_context=unavailable()
        self.layer_context_folder=None
        self._reconcile_lock=asyncio.Lock()
        self._terminal_reconcile=None
        self._receipt_watch=None
        self._stop_receipt_watch=asyncio.Event()
        self._recovery_feedback=''
        if self.transport.pending.value or self.transport.pending.error:
            self.busy=True
            if self.transport.pending.value:
                pending=self.transport.pending.value
                self._active_task_id=pending['task_id']
                if 'task_record' in pending:self.tasks.restore_uxp_task(pending['task_record'])

    def native_running(self):
        future=getattr(self.transport,'native_future',None)
        return future is not None and not future.done()

    def has_active_operation(self):
        if self.native_running():return True
        worker = getattr(self, '_operation_future', None)
        if getattr(self, '_uxp_worker_active', False) or (worker is not None and not worker.done()):
            return True
        pending = self.transport.pending
        if pending.value or pending.error:
            return False
        return bool(self.busy)

    def can_resume_reconciliation(self):
        pending = self.transport.pending
        worker = getattr(self, '_operation_future', None)
        if (not pending.value or pending.error or self.tasks.persistence_error or self.native_running() or
                getattr(self, '_uxp_worker_active', False) or worker and not worker.done()):
            return False
        try:
            task = self.tasks.get(pending.value['task_id'])
            return (task['state'] == 'result-unknown' and task.get('channel') == 'uxp-local-files' and pending.matches_task(task) and
                    pending.matches_disk())
        except (KeyError, OSError, ValueError):
            return False

    async def dismiss_pending(self):
        """Archive an orphaned/unverifiable pending record and release the active slot without fabricating an outcome."""
        async with self._reconcile_lock:
            pending = self.transport.pending
            if not isinstance(pending, PendingUxp):
                return {'active': False, 'message': '没有待核对的 UXP 任务'}
            if not pending.value and not pending.error:
                return {'active': False, 'message': '没有待核对的 UXP 任务'}
            if self.has_active_operation():
                raise RuntimeError('原 UXP 操作仍在执行中，不能归档待核对记录')
            snap = pending.snapshot()
            history_missing = False
            if pending.value:
                try:
                    self.tasks.get(pending.value['task_id'])
                except ValueError:
                    history_missing = True
            if not pending.error and not history_missing and snap.get('session_current'):
                raise RuntimeError('原 UXP 会话仍在运行，请先点“核对 UXP 任务结果”或等待原操作结束')
            archive_path = ''
            if pending.path.exists():
                archive_dir = pending.path.parent / 'uxp-pending-archive'
                archive_dir.mkdir(parents=True, exist_ok=True)
                stamp = time.strftime('%Y%m%d-%H%M%S')
                suffix = (pending.value or {}).get('task_id') or 'invalid'
                target = archive_dir / f'uxp-pending-{stamp}-{suffix}.json'
                await asyncio.to_thread(shutil.copy2, pending.path, target)
                archive_path = str(target)
            await asyncio.to_thread(pending.clear)
            pending.error = ''
            self.busy = False
            self._recovery_feedback = '已归档原 UXP 待核对记录并解除锁定（保留原证据，未重发操作）'
            return {'active': False, 'archived': archive_path, 'message': self._recovery_feedback}

    async def reconcile_result(self):
        """Read original receipt only; never publish a request or query PS state."""
        async with self._reconcile_lock:
            pending=self.transport.pending
            if not isinstance(pending,PendingUxp):return {'active':False}
            if not pending.value:return pending.snapshot()
            self.busy=True
            if not pending.matches_disk():
                return {**pending.snapshot(),'phase':'identity-changed','message':'待核对记录已变化，已暂停修改'}
            if self.native_running() or getattr(self,'_uxp_worker_active',False):
                return {**pending.snapshot(),'phase':'running','message':'Photoshop 正在执行原请求，等待退出'}
            task_id=pending.value['task_id']
            try:task=self.tasks.get(task_id)
            except ValueError:return {**pending.snapshot(),'message':'原任务历史记录缺失，保留待核对记录并阻止修改'}
            if task.get('channel') != 'uxp-local-files':
                return {**pending.snapshot(),'message':'待核对记录与原任务通道不符，已保留记录并暂停修改'}
            if task['state'] in ('succeeded','failed'):
                # An older modal boundary could strip the rollback-unknown flag
                # and incorrectly classify this receipt as a known failure.
                # The matching original receipt takes priority over that state.
                original=await asyncio.to_thread(pending.read_result,allow_unknown=True)
                if original is None or original.get('result_unknown'):return pending.snapshot()
                expected='succeeded' if original['phase']=='completed' else 'failed'
                if task['state']!=expected or not pending.matches_task(task,original):
                    return {**pending.snapshot(),'message':'原任务历史与原回执不匹配，保留待核对记录'}
                await self.tasks.flush()
                await asyncio.to_thread(pending.clear)
                self.busy=False
                if task.get('reconciled'):
                    self.last_error=task.get('error','')
                    self._recovery_feedback='UXP 最终结果已核对：'+task.get('message','')+'；未重复执行'
                return {'active':False}
            # A live worker still owns the result callback; do not release busy
            # or overwrite its outcome while it waits for the same receipt.
            if task['state']!='result-unknown' or (not task.get('restored') and getattr(self,'_operation_future',None) is not None and not self._operation_future.done()):
                return pending.snapshot()
            if not pending.matches_task(task):
                return {**pending.snapshot(),'message':'待核对记录与原任务身份不匹配，保留记录并暂停修改'}
            response=await asyncio.to_thread(pending.read_result)
            if response is None:return pending.snapshot()
            success=response['phase']=='completed'
            try:message=self._result_message(task['action'],json.dumps(response['result'])) if success else '原 UXP 任务已确认失败，未重复执行'
            except (ValueError,KeyError,TypeError):return pending.snapshot()
            self.tasks.confirm_uxp_result(task_id,'succeeded' if success else 'failed',message=message,
                error='' if success else response['error'],reconciled=True,
                uxp_request_id=response['id'],uxp_session=response['session'],
                **({'target':captured_target(response,response['session'])} if success and pending.value.get('capture_current') else {}))
            await self.tasks.flush()
            await asyncio.to_thread(pending.clear)
            self.busy=False
            self.last_error='' if success else response['error']
            self._recovery_feedback='UXP 最终结果已核对：'+message+'；未重复执行'
            self._queue_changed.set()
            return {'active':False,'message':self._recovery_feedback,'task_id':task_id}

    async def status(self,force=False):
        await self.reconcile_result()
        return await super().status(force)

    async def _follow_receipt(self,journal):
        # Cover the gap before the regular status poll. Never start another
        # Photoshop call or cancel an in-progress durable history flush.
        pending=self.transport.pending
        try:
            for delay in (.1,.3,.7,1.5):
                if self.closed or pending.value is not journal:return
                try:
                    await asyncio.wait_for(self._stop_receipt_watch.wait(),delay)
                    return
                except asyncio.TimeoutError:pass
                if self.closed or pending.value is not journal:return
                if self.has_active_operation():continue
                await self.reconcile_result()
        except Exception:
            logging.exception('Late UXP receipt retained for status reconciliation')
        finally:self._receipt_watch=None

    async def _check_dispatch_history(self, channel):
        if (channel in (None,'uxp-local-files') and isinstance(self.transport,UxpTransport) and
                self.transport.task_history is self.tasks):
            # UxpTransport durably records the same task and target before
            # publishing any mutation, independently of the UI history file.
            self.tasks.check_persistence()
        else:await super()._check_dispatch_history(channel)

    async def _execute_task(self,*args,**kwargs):
        await self.reconcile_result()
        if not self.busy:self._recovery_feedback=''
        try:result=await super()._execute_task(*args,**kwargs)
        except BaseException:
            await self.reconcile_result()
            pending=self.transport.pending
            if (not self.closed and isinstance(pending,PendingUxp) and pending.value and
                    self._receipt_watch is None):
                self._receipt_watch=asyncio.create_task(self._follow_receipt(pending.value))
            raise
        if not await self._defer_clipboard_reconcile(result):await self.reconcile_result()
        return result

    async def _defer_clipboard_reconcile(self, result):
        pending=self.transport.pending
        journal=pending.value if isinstance(pending,PendingUxp) else None
        record=journal.get('task_record') if journal else None
        if (not record or self.closed or record['id']!=result.get('task_id') or
                record['action'] not in CLIPBOARD_ACTIONS['pasteStyle']):return False
        self.busy=True
        receipt=await asyncio.to_thread(pending.read_result)
        if pending.value is not journal or not receipt or receipt['phase']!='completed':return False
        details=receipt['result']
        if (details.get('verified') is not True or details.get('cancelled') or
                journal.get('smart_paste') and details.get('executed') is not True):return False
        task=self.tasks.get(record['id'])
        if task['state']!='succeeded' or not pending.matches_task(task,receipt):return False
        # Keep busy and the original journal while completing task history.
        # The next dispatch still enters reconcile_result's single lock.
        self._terminal_reconcile=asyncio.create_task(self._finish_clipboard_reconcile())
        return True

    async def _finish_clipboard_reconcile(self):
        try:await self.reconcile_result()
        except Exception as error:
            self.last_error=str(error)
            logging.exception('Verified clipboard result retained for recovery')
        finally:self._terminal_reconcile=None

    async def close(self):
        self.closed=True
        self._stop_receipt_watch.set()
        try:
            if self._receipt_watch:await asyncio.shield(self._receipt_watch)
            if self._terminal_reconcile:await asyncio.shield(self._terminal_reconcile)
        finally:
            await asyncio.to_thread(close_idle)
            await super().close()

    def _transport_token(self):
        if isinstance(self.transport,UxpTransport):return self.transport.token()
        return json.loads(self.transport.config.read_text('utf-8-sig'))['token']

    def request_menu_context(self, epoch, *, shape_not_before_ms=None):
        if isinstance(self.transport,UxpTransport):folder,heartbeat=self.transport.menu_binding()
        else:folder,heartbeat=self._observe_transport()
        probe=version(heartbeat.get('probe_version'))
        if probe<(0,3,14):return None
        token=self._transport_token()
        # New plugins publish basic eligibility before optional paint metadata.
        # Allow a slow host to finish this read-only request without relaxing
        # snapshot freshness, request identity, or any mutation target checks.
        lifetime=10 if probe>=(0,3,17) else 3
        deadline=time.monotonic()+lifetime
        request={'id':secrets.token_hex(16),'session':heartbeat['session'],'token':token,'expires_at_ms':int(time.time()*1000)+lifetime*1000}
        if shape_not_before_ms is not None:
            request['shape_not_before_ms']=shape_not_before_ms
        temporary=folder/(request['id']+'.menu.tmp')
        try:
            temporary.write_text(json.dumps(request),'utf-8')
            # UXP briefly holds its read handle without delete sharing. Retry
            # only publication of this same, not-yet-accepted request; no new
            # ID, request replay, longer expiry or keyboard-hook wait.
            publish_request(temporary,folder/'menu-context-request.json')
            if isinstance(self.transport,UxpTransport):self.transport.notify_plugin(heartbeat,'?')
        except BaseException:
            temporary.unlink(missing_ok=True)
            raise
        return {'id':request['id'],'session':request['session'],'folder':folder,'epoch':epoch,'deadline':deadline,
                'completion_deadline':deadline+20 if probe>=(0,3,39) else deadline}

    def cancel_menu_context(self, request):
        # Read-only observation cancellation, never an operation cancellation.
        # Called by the layer monitor, outside the window/keyboard lock.
        token=self._transport_token()
        value={'id':request['id'],'session':request['session'],'token':token}
        folder=request['folder'];temporary=folder/(request['id']+'.cancel-menu.tmp')
        try:
            temporary.write_text(json.dumps(value),'utf-8')
            publish_request(temporary,folder/'menu-context-cancel.json')
        finally:
            if temporary.exists():temporary.unlink()

    def read_layer_context(self):
        # Called by the desktop monitor, never by the low-level hook or open().
        try:
            folder,heartbeat=self._observe_transport()
            self.layer_context_folder=folder
        except (OSError,ValueError,RuntimeError,KeyError,TypeError):
            self.layer_context_folder=None
            self.layer_context=unavailable()
            return self.layer_context
        try:
            source=folder/'layer-context.json'
            stat=source.stat()
            if stat.st_size>32768:raise ValueError('Layer metadata exceeds limit')
            key=(folder,heartbeat['session'],stat.st_mtime_ns,stat.st_size,stat.st_ino)
            cached=getattr(self,'_layer_file_cache',None)
            if cached and cached[0]==key:
                raw,checked=cached[1:]
            else:
                raw=json.loads(source.read_text('utf-8-sig'))
                checked=None
            if checked is None:
                checked=validate(raw,heartbeat['session'])
                after=source.stat()
                # A cached result belongs only to this stable file and session.
                # Future-dated metadata must be eligible for a fresh check later.
                if (after.st_mtime_ns,after.st_size,after.st_ino)==key[2:]:
                    self._layer_file_cache=(key,raw,checked if checked.get('session')==heartbeat['session'] else None)
            # Callers can edit their own copy. An unchanged file never renews its age.
            # Validated selections contain only integers. Copy even large
            # selections in one pass, keeping arbitrary nested metadata private.
            if fresh(checked):
                self.layer_context={k:(v.copy() if k=='layer_ids' else copy.deepcopy(v)
                                       if isinstance(v,(dict,list)) else v) for k,v in checked.items()}
            else:self.layer_context=unavailable()
        except (OSError,ValueError,RuntimeError,KeyError,TypeError):
            # A reader may meet UXP's short overwrite window. Retain only a
            # recent snapshot from this exact plugin session, never an old host.
            if self.layer_context.get('session')!=heartbeat.get('session') or not fresh(self.layer_context):
                self.layer_context=unavailable()
        return self.layer_context

    def _status_snapshot(self):
        value=super()._status_snapshot()
        value['execution_backend']='uxp-local-files'
        value['layer_context']=self.layer_context
        recovery=self.transport.pending.snapshot() if isinstance(self.transport.pending,PendingUxp) else {'active':False}
        if recovery['active']:
            if self.native_running() or getattr(self,'_uxp_worker_active',False):
                recovery.update(phase='running',message='Photoshop 正在执行原请求，等待退出')
            elif self.transport.pending.value and not self.transport.pending.matches_disk():
                recovery.update(phase='identity-changed',message='待核对记录已变化，已暂停修改')
            monitor=getattr(self.transport,'native_diagnostics',None)
            if isinstance(monitor,NativeDiagnostics) and recovery['phase'] in ('running','exit-unconfirmed'):
                diagnostic=monitor.snapshot(recovery)
                if diagnostic:
                    recovery.update(com=diagnostic,message=diagnostic['message'])
            value.update(message=recovery['message'],status_wait_reason='uxp-result-pending',status_fresh=False,busy=True)
        elif self._recovery_feedback:recovery['message']=self._recovery_feedback
        value['uxp_recovery']=recovery
        try:
            _,heartbeat=self._observe_transport()
            value['uxp_ready']=compatible(heartbeat.get('probe_version')) and wall_time_ms(time.time)-heartbeat.get('plugin_time_ms',0)<15000
            value['uxp_version']=heartbeat.get('probe_version')
            value['layer_preview_available']=heartbeat.get('layer_preview_available') is True
            value['gradient_map_commit_available']=heartbeat.get('gradient_map_commit_available') is True
            value['layer_thumbnail_available']=False
            value['photoshop_version']=heartbeat.get('photoshop_version')
            names=heartbeat.get('tool_patterns')
            value['tool_patterns']=[n for n in names[:128] if isinstance(n,str) and 0<len(n)<=128] if isinstance(names,list) else []
            value['label_session']=heartbeat.get('session')
            value['extended_label_colors']=heartbeat.get('extended_label_colors') is True
            capability=heartbeat.get('document_redraw_available')
            value['document_redraw_available']=capability if type(capability) is bool else None
            value['legacy_preview_available']=heartbeat.get('legacy_preview_available') is True
            value['native_gradient_view_available']=heartbeat.get('native_gradient_view_available') is True
            value['shape_clipboard_available']=(heartbeat.get('shape_clipboard_available') is True or
                bool(heartbeat.get('session')) and getattr(self,'_paint_clipboard_session',None)==heartbeat.get('session'))
            value['layer_observation']=heartbeat.get('layer_observation',{})
        except (OSError,ValueError,RuntimeError):value['uxp_ready']=False
        return value

    def _capture_target(self):
        if self.focus_guard:self.focus_guard()
        target=self.transport.call('capture')['target']
        self._captured_target=target
        self._captured_app=target['session']
        return {**target,'instance_binding':target['session']}

    def _execute(self, action, before_publish=None, *, tool_style=None, inspect_tool=False, style_source=None, prepare_tool=False, cancel_tool=False):
        if self.focus_guard:self.focus_guard()
        if not self._captured_target:raise RuntimeError('未固定 UXP 目标')
        direct=self._captured_target.get('capture_current') is True
        payload={'capture_current':True,'capture_session':self._captured_app} if direct else {'target':self._captured_target}
        if action.startswith('label.') or action=='color':
            payload.update(command='label',color=action.split('.',1)[1] if '.' in action else 'orange')
        else:payload['command']=action
        if tool_style is not None:
            if action not in SHAPE_TOOLS or direct:raise ValueError('形状工具缺少固定目标')
            payload['tool_style']=tool_style
            if style_source:payload['style_source']=style_source
        if inspect_tool:
            if action not in SHAPE_TOOLS or direct or tool_style is not None:raise ValueError('无效的形状设置读取')
            payload['inspect_tool']=True
            if prepare_tool:payload['prepare_tool']=True
        if cancel_tool:
            if action not in SHAPE_TOOLS or direct or inspect_tool or tool_style is not None or not style_source:
                raise ValueError('无效的形状工具恢复')
            payload.update(cancel_tool=True,style_source=style_source)
        self.transport.task_id=self._active_task_id
        self._uxp_worker_active=True
        try:
            if before_publish:payload['before_publish']=before_publish
            response=self.transport.call('set_label',**payload)
            if inspect_tool or cancel_tool or action=='tool.pen':
                proof=response.get('result',{})
                if cancel_tool:
                    confirmed=proof.get('restored') is True and proof.get('style_source')==style_source
                elif inspect_tool and proof.get('prepared') is True:
                    confirmed=(prepare_tool and proof.get('shape_mode') is True and
                               bool(response.get('id')) and proof.get('style_source')==response['id'])
                elif inspect_tool:
                    confirmed=proof.get('restored') is True
                else:
                    confirmed=proof.get('shape_mode') is True
                if (not confirmed or proof.get('verified') is not True or
                        proof.get('tool')!=action.split('.')[1]+'Tool'):
                    raise UxpResultUnknown('形状工具状态回执待核对，不重发')
            if tool_style is not None and (response.get('result',{}).get('style_verified') is not True or
                    response['result'].get('tool')!=action.split('.')[1]+'Tool'):
                raise UxpResultUnknown('形状工具参数回执待核对，不重发')
            if direct:
                try:bound=captured_target(response,self._captured_app)
                except ValueError as error:raise UxpResultUnknown('快捷键目标收据待核对；不重发') from error
            # The plugin captured this selection after the mutation, before its
            # final receipt. Hand it to the desktop before completion feedback;
            # do not reuse the pre-creation cache in a freshly opened menu.
            if action == SMART_PASTE:
                try:
                    checked_clipboard_reply('pasteStyle', response['result'], bound)
                except (KeyError, TypeError, ValueError) as error:
                    raise UxpResultUnknown('剪贴板原操作回执待核对；不重发') from error
            if ((action not in SHAPE_TOOLS and action != SMART_PASTE) or 'layer_context' in response
                    or response.get('result',{}).get('selection_cleared') is True):
                context=validate(response.get('layer_context'),self._captured_app)
                self.layer_context=context if fresh(context) else unavailable()
            elif self.layer_context.get('session')!=self._captured_app or not fresh(self.layer_context):
                self.layer_context=unavailable()
            if action=='shape.copyPaint' and response.get('result',{}).get('shape_clipboard_available') is True:
                self._paint_clipboard_session=self._captured_app
            return json.dumps({**response['result'],**({'captured_target':bound} if direct else {})})
        finally:self._uxp_worker_active=False

    def _prepare_direct_caps(self, *, routing_session=None):
        if self.focus_guard:self.focus_guard()
        # Smart paste and direct group actions can have a routing session. The transport checks
        # the current host, session and minimum protocol under its lease before
        # creating PendingUxp; capture only supplies a placeholder for that bind.
        if routing_session is not None:
            session=routing_session
        else:
            _,heartbeat=self.transport.menu_binding() if isinstance(self.transport,UxpTransport) else self._observe_transport()
            if version(heartbeat.get('probe_version'))<(0,3,34):return self._capture_target()
            session=heartbeat.get('session')
        if not isinstance(session,str) or not session:raise RuntimeError('UXP 会话不可用，未提交操作')
        # No cached layer is treated as a target. The same UXP request will
        # capture, durably record, then revalidate the fresh selection in PS.
        self._captured_app=session
        self._captured_target={'session':session,'capture_current':True}
        return {**self._captured_target,'instance_binding':session}

    def _direct_caps_result_target(self,result):
        if self._captured_target.get('capture_current'):
            try:return captured_target(json.loads(result),self._captured_app)
            except ValueError as error:raise UxpResultUnknown('快捷键目标收据待核对；不重发') from error
        return {**self._captured_target,'instance_binding':self._captured_app}

    def _bind_menu_target(self,target,focus_guard=None,*,canvas_tool=False,creation=False,multi_layers=False):
        guard=focus_guard or self.focus_guard
        if guard:guard()
        if (not isinstance(target,dict) or not isinstance(target.get('session'),str) or not target['session'] or
            type(target.get('document_id')) is not int or target['document_id']<=0 or
            not isinstance(target.get('layer_ids'),list)):
            raise ValueError('Invalid frozen menu target')
        if (canvas_tool or multi_layers) and len(target['layer_ids'])>1:
            from .operation_target import validate_target
            validate_target(target)
        elif not ((canvas_tool or creation) and target['layer_ids']==[] and 'active_layer_id' in target and target['active_layer_id'] is None):
            if (len(target['layer_ids'])!=1 or type(target['layer_ids'][0]) is not int or target['layer_ids'][0]<=0 or
                    target.get('active_layer_id')!=target['layer_ids'][0]):
                raise ValueError('Invalid frozen single-layer menu target')
        self._captured_target={key:target[key] for key in ('session','document_id','active_layer_id','layer_ids')}
        self._captured_target['layer_ids']=list(target['layer_ids'])
        self._captured_app=target['session']
        return {**self._captured_target,'instance_binding':target['session']}

    def _bind_collapse_target(self,frozen):
        # A multi-selection snapshot has no active ID. Capture it once and
        # require the original menu selection, including its group targets.
        ids=frozen['layer_ids']
        if len(ids)==1:
            target=self._bind_menu_target({**frozen,'active_layer_id':ids[0]})
        else:
            target=self._capture_target()
            if any(target.get(k)!=frozen[k] for k in ('session','document_id','layer_ids')):
                raise TaskCancelled('所选图层已改变，请重新打开菜单')
        self._captured_target['collapse_group_ids']=list(frozen['collapse_group_ids'])
        return {**target,'collapse_group_ids':self._captured_target['collapse_group_ids']}

    async def execute(self, action, before_dispatch=None, enqueue=False, frozen_target=None, capture_current=False, tool_style=None, inspect_tool=False, style_source=None, prepare_tool=False, cancel_tool=False):
        if action=='document.recent':raise ValueError('请从首页最近预设列表选择尺寸')
        if action=='collapseGroups' and not capture_current and (not frozen_target or not frozen_target.get('collapse_group_ids')):
            raise ValueError('折叠所在组需要已确认的图层菜单目标')
        if self.execution_guard:self.execution_guard()
        if prepare_tool and not inspect_tool:raise ValueError('形状预选需要读取当前样式')
        if tool_style is not None or inspect_tool or cancel_tool:
            from .commands import shape_tool_style
            if action not in SHAPE_TOOLS or capture_current or enqueue:raise ValueError('形状工具设置需要画布菜单')
            if cancel_tool and (not frozen_target or not style_source or inspect_tool or tool_style is not None):
                raise ValueError('恢复形状工具需要预选时的目标')
            style=None if inspect_tool or cancel_tool else shape_tool_style(tool_style)
            capture=None
            if frozen_target is not None:
                frozen={**frozen_target,'layer_ids':list(frozen_target.get('layer_ids',[]))}
                capture=lambda:self._bind_menu_target(frozen,canvas_tool=True)
            return await self._execute_task(action,before_dispatch,capture=capture,
                                            execute=lambda _:self._execute(action,tool_style=style,inspect_tool=inspect_tool,
                                                style_source=style_source,prepare_tool=prepare_tool,cancel_tool=cancel_tool))
        if action in READ_ONLY_PAINT_COPY:
            installed,session=await asyncio.to_thread(self.clipboard_protocol)
            if installed>=SMART_CLIPBOARD_VERSION:
                if not isinstance(session,str) or not session:raise TaskCancelled('剪贴板会话不可用，未提交复制')
                return await self._execute_fixed_copy(action,session,frozen_target,before_dispatch)
        if frozen_target is not None:
            # The menu already froze one selected layer. The plugin rechecks
            # session/document/active selection inside its modal before writes;
            # another capture IPC would only rediscover the same identity.
            frozen={**frozen_target,'layer_ids':list(frozen_target.get('layer_ids',[]))}
            if action=='collapseGroups':
                frozen['collapse_group_ids']=list(frozen['collapse_group_ids'])
                return await self._execute_task(action,before_dispatch,capture=lambda:self._bind_collapse_target(frozen))
            if action in SHAPE_TOOLS:
                return await self._execute_task(action,before_dispatch,capture=lambda:self._bind_menu_target(frozen,canvas_tool=True))
            if action in DOCUMENT_CREATIONS and frozen_target.get('layer_ids')==[]:
                return await self._execute_task(action,before_dispatch,capture=lambda:self._bind_menu_target(frozen,creation=True))
            binder=self._bind_batch_mask_target if (action in ('shape.pastePaint','pasteStyle') or action in PAINT_CLIPBOARD and action.startswith('shape.paste')) and len(frozen['layer_ids'])>1 else self._bind_menu_target
            return await self._execute_task(action,before_dispatch,capture=lambda:binder(frozen))
        if capture_current and action in DIRECT_CAPS:
            capture=self._prepare_direct_caps
            if action=='collapseGroups':
                route=self._recent_protocol()
                if route and route[0]>=(0,3,288):
                    capture=lambda:self._prepare_direct_caps(routing_session=route[1])
            return await self._execute_task(action,before_dispatch,capture=capture,result_target=self._direct_caps_result_target)
        return await super().execute(action,before_dispatch,enqueue=False)

    async def _execute_fixed_copy(self, action, session, frozen_target, before_dispatch):
        if self.closed:raise RuntimeError('服务正在退出')
        if self.busy:raise RuntimeError('上一项操作尚未完成，请稍后再试')
        self.busy=True
        reader=None
        def release(completed=None):
            if completed is not None and not completed.cancelled():completed.exception()
            self.busy=False
            self._queue_changed.set()
        try:
            if self.focus_guard:await asyncio.to_thread(self.focus_guard)
            if frozen_target is None:
                response=await asyncio.to_thread(self.transport.call,'capture',expected_session=session,timeout=6)
                frozen_target=response.get('target')
            bound=captured_target({'captured_target':frozen_target},session)
            if len(bound['layer_ids'])!=1:raise ValueError('复制形状外观需要单选')
            if before_dispatch:await before_dispatch(bound)
            target={key:value for key,value in bound.items() if key!='instance_binding'}
            reader=asyncio.get_running_loop().run_in_executor(self.executor,self.copy_clipboard,
                session,{'command':action,'target':target})
            details=await asyncio.shield(reader)
            result=json.dumps({key:value for key,value in details.items() if key not in ('command','target','executed')})
            return {'message':self._result_message(action,result),'result':result,'target':bound,'task_id':None}
        finally:
            if reader is not None and not reader.done():reader.add_done_callback(release)
            else:release()

    def _recent_protocol(self):
        # This hint chooses a route only. The live transport still checks the
        # matching session and protocol immediately before publishing anything.
        hint=getattr(self,'_clipboard_protocol_hint',None)
        if hint and 0<=time.monotonic()-hint[0]<.4 and hint[2]:
            return hint[1],hint[2]

    def clipboard_protocol(self):
        route=self._recent_protocol()
        if route:return route
        try:
            _, heartbeat = self._observe_transport()
            return version(heartbeat.get('probe_version')), heartbeat.get('session')
        except (OSError, ValueError, RuntimeError):
            return (0, 0, 0), None

    def copy_clipboard(self, session, selection=None, before_publish=None, action_name='copyStyle'):
        if self.execution_guard:self.execution_guard()
        if self.focus_guard:self.focus_guard()
        response = self.transport.call('inspect', clipboard_smart_copy={} if selection is None else selection,
                                       expected_session=session, before_publish=before_publish, timeout=6)
        details = response.get('clipboard_result')
        if not isinstance(details, dict) or response.get('session') != session:
            raise UxpRequestFailed('剪贴板读取回执不完整')
        target = None
        if details.get('executed') or details.get('commands'):
            target = captured_target({'captured_target': details.get('target')},session)
        checked_clipboard_reply(action_name, details, target)
        if selection is not None:
            if 'direct' in selection:
                if details.get('executed') and details.get('command') != selection['direct']:
                    raise UxpRequestFailed('剪贴板直出复制回执与请求不符')
            elif (not details.get('executed') or details.get('command') != selection['command'] or
                    details.get('target') != selection['target']):
                raise UxpRequestFailed('剪贴板复制回执与原选项或目标不符')
        if details.get('commands') and (not isinstance(details.get('cache_token'), str) or
                not details['cache_token'].startswith(session+':clipboard:') or len(details['cache_token'])>128):
            raise UxpRequestFailed('剪贴板读取回执缺少缓存身份')
        if details.get('executed') and details.get('shape_clipboard_available') is True:
            self._paint_clipboard_session=session
        return details

    async def paste_clipboard(self, session, before_dispatch, before_publish):
        if self.execution_guard:self.execution_guard()
        if not isinstance(session,str) or not session:raise TaskCancelled('剪贴板会话不可用，未提交粘贴')
        return await self._execute_task('pasteStyle', before_dispatch,
            capture=lambda:self._prepare_direct_caps(routing_session=session),
            execute=lambda _:self._execute(SMART_PASTE, before_publish=before_publish),
            result_target=self._direct_caps_result_target)

    def _result_message(self, action, result):
        if action=='pasteStyle':
            details=json.loads(result)
            if details.get('executed') is True and not details.get('cancelled'):
                return validate_command(details['command']).label+'已完成'
            if details.get('not_executed') is True:
                return '已读取剪贴板选项' if details.get('commands') else '当前目标无可粘贴的剪贴板内容'
        return super()._result_message(action, result)

    async def restore_gradient_tool(self,target,temporary,previous,guard):
        if self.execution_guard:self.execution_guard()
        def write(action):
            self.transport.task_id=self._active_task_id
            self._uxp_worker_active=True
            try:
                reply=self.transport.call('set_label',command=action,target=self._captured_target,
                    navigation_tool=temporary,previous_tool=previous,before_publish=guard)
                result=reply['result']
                if result.get('verified') is not True or result.get('view',{}).get('tool')!=previous:
                    raise RuntimeError('导航工具恢复未确认')
                return json.dumps(result)
            finally:self._uxp_worker_active=False
        result=await self._execute_task('gradient.restoreTool',
            capture=lambda:self._bind_menu_target(target,focus_guard=guard),execute=write)
        return json.loads(result['result'])['view']

    async def execute_frame(self,preview,before_dispatch=None,exit_id=None):
        if self.execution_guard:self.execution_guard()
        gradient = None if exit_id or preview.solo else preview.gradient_target
        def write(action):
            self.transport.task_id=self._active_task_id;self._uxp_worker_active=True
            try:
                gesture=({'exit_isolation':exit_id} if exit_id else
                         {'frame_preview':True,'preview':preview,'frame_solo':preview.solo})
                if gradient is not None:gesture.update(gradient_frame=True,return_gradient_view=True)
                response=self.transport.call('set_label',command='layer.frame',target=self._captured_target,**gesture)
                result=response.get('result') or {}
                if (gradient is not None and response.get('session')==gradient['session'] and
                        result.get('verified') is True and result.get('cancelled') is False):
                    preview.gradient_view=result.get('gradient_view')
                value=validate(response.get('layer_context'),self._captured_app)
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(response['result'])
            finally:self._uxp_worker_active=False
        capture=(lambda:self._bind_menu_target(gradient)) if gradient is not None else self._capture_target
        return await self._execute_task('layer.frame',before_dispatch,capture=capture,execute=write,interactive=True)

    def _bind_batch_mask_target(self,target):
        from .operation_target import validate_target
        if self.focus_guard:self.focus_guard()
        bound=validate_target(target)
        if not isinstance(target.get('session'),str) or not target['session'] or not 2<=len(bound['layer_ids'])<=128:
            raise ValueError('Invalid frozen batch mask target')
        self._captured_app=target['session'];self._captured_target={**bound,'session':target['session']}
        return {**self._captured_target,'instance_binding':self._captured_app}

    async def execute_layer_move(self, target, params, before_dispatch):
        from .operation_target import validate_target
        from .layer_move import move_params
        params = move_params(params)
        frozen = validate_target(target)
        if not target.get('session') or params['target_ids'] != frozen['layer_ids']:
            raise ValueError('移动目标与选区不一致')
        frozen['session'] = target['session']
        if self.execution_guard:self.execution_guard()

        def capture():
            bound = self._capture_target()
            if self._captured_target != frozen:raise RuntimeError('移动前选区已改变')
            return bound

        def write(action):
            if self.focus_guard:self.focus_guard()
            self.transport.task_id=self._active_task_id
            self._uxp_worker_active=True
            try:
                response=self.transport.call('set_label',command=action,target=frozen,move=params,
                                             move_marker=target.get('move_marker'))
                return json.dumps(response['result'])
            finally:self._uxp_worker_active=False

        return await self._execute_task('layer.moveToTarget',before_dispatch,capture=capture,execute=write)

    async def execute_focus(self,session,destination,before_dispatch=None):
        if self.execution_guard:self.execution_guard()
        def capture():
            target=self._capture_target()
            if target['session']!=session:raise RuntimeError('搜索会话已改变，请重新搜索')
            return target
        def write(action):
            if self.focus_guard:self.focus_guard()
            self.transport.task_id=self._active_task_id;self._uxp_worker_active=True
            try:
                response=self.transport.call('set_label',command='layer.focus',target=self._captured_target,destination=destination)
                value=validate(response.get('layer_context'),session)
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(response['result'])
            finally:self._uxp_worker_active=False
        return await self._execute_task('layer.focus',before_dispatch,capture=capture,execute=write)

    async def execute_text(self,target,params,action,before_dispatch=None,proof_history=None,proof_scale=1,proof_isolated=False):
        from .text_tools import replace_parameters,split_parameters
        if action not in ('text.replace','text.split','text.proof'):raise ValueError('无效的文字操作')
        multi_edits=False
        if action=='text.replace' and isinstance(params,dict) and 'multi_edits' in params:
            if proof_history is not None or set(params)!={'revision','multi_edits'}:
                raise ValueError('批量文字参数无效')
            revision=params['revision'];edits=params['multi_edits']
            if (not isinstance(revision,str) or not 1<=len(revision)<=128 or
                    not isinstance(edits,list) or not 1<=len(edits)<=64):
                raise ValueError('批量文字参数无效')
            checked=[]
            for item in edits:
                if not isinstance(item,dict) or type(item.get('layer_id')) is not int or item['layer_id']<=0:
                    raise ValueError('批量文字目标图层无效')
                body={k:v for k,v in item.items() if k!='layer_id'}
                checked.append({'layer_id':item['layer_id'],**replace_parameters(body,allow_xmp=False)})
            params={'revision':revision,'multi_edits':checked}
            multi_edits=True
        elif action=='text.replace' and isinstance(params,dict) and params.get('new_text') is True:
            from .text_object import table_position
            if proof_history is not None:raise ValueError('新建普通文字不使用旧图层草稿')
            params=dict(params);params.pop('new_text');position=table_position(params.pop('position',None))
            params={**replace_parameters(params),'new_text':True,'position':position}
        else:
            params=split_parameters(params) if action=='text.split' else replace_parameters(params,allow_xmp=True)
        if self.execution_guard:self.execution_guard()
        proof_frame=None
        def write(action):
            nonlocal proof_frame
            if self.focus_guard:self.focus_guard()
            self.transport.task_id=self._active_task_id;self._uxp_worker_active=True
            try:
                response=self.transport.call('set_label',command=action,target=self._captured_target,text=params,
                    **({'proof_history':proof_history} if proof_history is not None else {}),
                    **({'proof_isolated':True} if proof_isolated else {}),
                    **({'proof_scale':proof_scale} if proof_scale>1 else {}))
                if action=='text.proof':
                    from .text_canvas import staged_frame
                    pending=self.transport.pending.value
                    if not pending or pending['id']!=response.get('id'):raise RuntimeError('草稿读取会话已改变')
                    proof_frame=staged_frame(Path(pending['folder']),response,self._captured_target,scale=proof_scale,isolated=proof_isolated)
                value=validate(response.get('layer_context'),self._captured_app)
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(response['result'])
            finally:self._uxp_worker_active=False
        try:
            result=await self._execute_task(action,before_dispatch,capture=lambda:self._bind_menu_target(target,multi_layers=multi_edits),execute=write)
            if proof_frame:result['frame']=proof_frame
            return result
        except BaseException:
            if proof_frame:proof_frame[0].close()
            raise

    async def execute_arrangement(self,target,params,before_dispatch=None):
        if self.execution_guard:self.execution_guard()
        def write(_action):
            if self.focus_guard:self.focus_guard()
            self.transport.task_id=self._active_task_id
            self._uxp_worker_active=True
            try:
                response=self.transport.call('set_label',command='layer.arrange',target=self._captured_target,arrangement=params)
                proof=response.get('result')
                if (not isinstance(proof,dict) or proof.get('verified') is not True
                        or response.get('execution_exit')!={'schema':1,'engine':'uxp-modal','exited':True}
                        or proof.get('revision')!=params['revision'] or proof.get('document_id')!=target['document_id']
                        or type(proof.get('count')) is not int or proof['count']!=len(params['items'])
                        or proof.get('smart_object',False) is not params['params'].get('smart_object',False)
                        or proof.get('fit',False) is not params['params'].get('fit',False)
                        or not arrangement_group_matches(proof,target,arrangement_mode(params))):
                    raise UxpResultUnknown('阵列图层核对失败，请检查 Photoshop，不自动重发')
                value=validate(response.get('layer_context'),self._captured_app)
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(proof)
            finally:self._uxp_worker_active=False
        return await self._execute_task('layer.arrange',before_dispatch,
            capture=lambda:self._bind_menu_target(target,multi_layers=True),execute=write)

    async def execute_dimension(self,target,params,before_dispatch=None):
        if self.execution_guard:self.execution_guard()
        def write(_action):
            if self.focus_guard:self.focus_guard()
            self.transport.task_id=self._active_task_id;self._uxp_worker_active=True
            try:
                response=self.transport.call('set_label',command='dimension.apply',target=self._captured_target,dimension=params)
                value=validate(response.get('layer_context'),self._captured_app)
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(response['result'])
            finally:self._uxp_worker_active=False
        allow_empty=not target.get('layer_ids')
        return await self._execute_task('dimension.apply',before_dispatch,dimension_count=len(params['rendered']),
            capture=lambda:self._bind_menu_target(target,multi_layers=len(target.get('layer_ids',[]))>1,creation=allow_empty),execute=write)

    async def execute_text_object(self,target,params,before_dispatch=None,proof_scale=None,proof_history=None,proof_isolated=False,*,in_place_fixture=None,_fixture_guard=None,_migrate_legacy=False,_published_list_control=None,_require_native_list=False,progress=None,table_layout=None):
        from .text_tools import replace_parameters,split_parameters
        from . import text_list,text_object
        params=dict(params);existing=params.pop('object_source',None);render=params.pop('object_render',None)
        conversion=params.pop('plain_conversion',None)
        if conversion is not None and (proof_scale is not None or not isinstance(conversion,dict) or
                not existing or existing.get('schema')!=1 or text_list.legacy_vector(existing) or
                'value' not in params or any(k in params for k in ('cells','breaks','new_text'))):
            raise ValueError('只能转换当前已确认的矢量文字对象')
        appearance=None
        if {'revision','cells'}<=set(params)<={'revision','cells','position','layout','style','text_edit'} and isinstance(params['revision'],str):
            if 'text_edit' in params:
                if existing or proof_scale is not None:raise ValueError('合并应用需要普通文字层')
                params['text_edit']=replace_parameters(params['text_edit'],allow_xmp=True)
                if params['text_edit']['revision']!=params['revision']:raise ValueError('文字目标不匹配')
            text_object.table_cells(params['cells'])
            if 'position' in params:text_object.table_position(params['position'])
            if 'layout' in params:text_object.table_layout(params['layout'])
            appearance=params.pop('style',existing.get('style') if isinstance(existing,dict) else None)
            if appearance is not None:text_object.table_style(appearance,len(params['cells'][0]),rows=len(params['cells']))
            if table_layout is not None:
                from .table_pdf import TableLayout
                if (type(table_layout) is not TableLayout or not appearance or appearance.get('wrap') is not True or
                        'text_edit' in params or proof_scale is not None):
                    raise ValueError('自动换行预览与表格写回请求不匹配')
        elif params.get('new_text') is True and existing is None and proof_scale is None:
            params.pop('new_text')
            position=text_object.table_position(params.pop('position',[.1,.1]))
            params={**replace_parameters(params),'new_text':True,'position':position}
        elif 'breaks' in params:
            if not existing or existing.get('schema')!=1 or text_list.legacy_vector(existing) or proof_scale is not None:
                raise ValueError('当前目标无法拆成独立文字对象')
            params=split_parameters(params)
        else:params=replace_parameters(params,allow_xmp=True)
        if table_layout is not None and 'cells' not in params:
            raise ValueError('表格预览只能用于表格写回')
        if existing is not None:
            import re
            text_object.source(existing)
            if not isinstance(render,str) or not re.fullmatch('[0-9a-f]{64}',render):raise ValueError('文字对象显示校验无效')
            params.update(object_source=existing,object_render=render)
            if conversion is not None:params['plain_conversion']=conversion
        if _migrate_legacy and _fixture_guard is None:
            raise ValueError('旧版排版迁移需要已核验的隔离文档')
        historical=bool(existing and (existing['schema']==2 or text_list.legacy_vector(existing)) and 'cells' not in params)
        if historical:
            styles=params.get('typography_runs',[])
            if 'typography' in params:styles=[*styles,params['typography']]
            supported={'range','size','color','leading','spaceBefore','spaceAfter'}
            if proof_scale is not None or 'kerning' in params or styles and (
                    not _migrate_legacy or any(set(style)-supported for style in styles)):
                raise ValueError('此历史文字对象不支持该排版操作')
        fixture_edit=bool(historical and _migrate_legacy and styles)
        if fixture_edit:
            from .legacy_mixed_acceptance import verify_dispatch
            verify_dispatch(existing,render,params)
        legacy_list=historical and not _migrate_legacy
        if _require_native_list and (_fixture_guard is None or not legacy_list or _published_list_control is not None):
            raise ValueError('旧版原生排版验收需要已核验的隔离列表')
        native_list_required=legacy_list and _published_list_control is None and (
            _require_native_list or _fixture_guard is None and os.environ.get('PX_MENU_LIST_V1_NATIVE_TRIAL')=='1')
        if _published_list_control is not None:
            from .text_list_migration_acceptance import PublishedListControl
            if type(_published_list_control) is not PublishedListControl or _fixture_guard is None or not legacy_list:
                raise ValueError('预渲染对照需要已核对的隔离历史列表')
            _published_list_control.verify(existing,render)
        if _migrate_legacy and not historical:raise ValueError('迁移需要已核验的历史列表对象')
        # The original list renderer applies its own hanging indents and marker
        # columns. Ask UXP only for the ordinary text edit in this case.
        dispatch={k:v for k,v in params.items() if k not in ('list_layout','list_xmp')} if historical else params
        if self.execution_guard:self.execution_guard()
        # The maintenance profile supplies an owned fixture check. Menu and
        # shortcut actions continue to require the normal Photoshop focus.
        guard=_fixture_guard or self.focus_guard
        proof_frame=None
        def write(_):
            nonlocal proof_frame
            if guard:guard()
            call=ComCall.isolated('native')
            self.transport.task_id=self._active_task_id;self._uxp_worker_active=True
            def native(application,folder,request,ready):
                import hashlib
                from .settings import atomic_json
                from .text_object_native import invoke
                def reject(error):
                    rejected={**{k:request[k] for k in ('id','session','operation','token')},'schema':1,'phase':'failed','error':str(error),'not_executed':True,'result_unknown':False,'execution_exit':{'engine':'backend-preflight','not_started':True,'exited':True}}
                    if historical:rejected['legacy_list_route']='legacy-list-v1-not-executed'
                    atomic_json(folder/('legacy-result-'+request['id']+'.json'),rejected)
                    return json.dumps(rejected)
                if 'breaks' in params:
                    try:
                        prepared=ready['prepared']
                        if prepared.get('before_render')!=render:raise ValueError('文字对象显示身份已改变')
                        groups=text_object.split_sources(existing,params,prepared)
                        prepared['before_pdf_bounds']=text_object.render_bounds(prepared['before_xmp'],existing['canvas'])
                    except (ValueError,KeyError,TypeError) as error:
                        return reject(error)
                    # A native invocation that loses its COM receipt must remain unknown.
                    return invoke(application,folder,{**request,'split_sources':groups},ready,existing,prepared['before_xmp'],progress=progress)
                try:
                    prepared=ready['prepared'];model=prepared['source'];native_list=None;public_started=None
                    if table_layout is not None and (model.get('schema')!=3 or
                            prepared.get('kind')!=('smart-object' if existing else 'new-table')):
                        raise ValueError('执行插件未确认与预览一致的表格写回类型')
                    if 'text_edit' in params and (prepared.get('kind')!='new-table' or
                            prepared.get('text_update',{}).get('text',{}).get('textKey')!=params['text_edit'].get('value')):
                        raise ValueError('执行插件未确认文字和表格的合并写入，请更新插件')
                    if historical:
                        if (proof_scale is not None or prepared.get('kind')!='smart-object' or model.get('schema')!=1
                                or model.get('canvas')!=existing['canvas'] or prepared.get('before_render')!=render
                                or text_object.read(prepared['before_xmp'])!=existing
                                or text_object.render_hash(prepared['before_xmp'])!=render):
                            raise ValueError('旧版文字对象或插件身份不匹配，请更新插件并重新读取')
                        if model['layer']['xmp']!=dispatch.get('list_xmp',existing['layer']['xmp']):
                            raise ValueError('旧版列表信息已改变，请重新读取')
                        if legacy_list and (native_list_required or _fixture_guard is None and
                                params.get('list_xmp',existing['layer']['xmp'])==existing['layer']['xmp']):
                            from .legacy_list_update import candidate
                            public_started=int(time.time()*1000)
                            if public_started>request['expires_at_ms']:raise ValueError('历史文字对象确认已过期')
                            native_list=candidate(application,folder,request,prepared,existing,params,
                                                  allow_list_change=native_list_required)
                        if native_list is not None:
                            model,content=native_list
                            output=folder/('text-object-'+request['id']+'.pdf')
                            with output.open('xb') as handle:handle.write(content)
                            prepared.update(source=model,legacy_list_route='native-list-v1',
                                vector_pdf_sha256=hashlib.sha256(content).hexdigest(),
                                render_started_ms=public_started,render_finished_ms=int(time.time()*1000),
                                external_text_bounds=[0,0,round(model['canvas']['width']),round(model['canvas']['height'])])
                        elif native_list_required:
                            raise ValueError('当前历史列表未能核验原生排版，旧文字源已保留')
                        elif legacy_list:
                            model={**model,'schema':2,'renderer':'list-v1',
                                   'layer':{**model['layer'],'xmp':params.get('list_xmp',existing['layer']['xmp'])}}
                            if existing['schema']==1:
                                # Persist the modern source envelope and its layout mode on subsequent edits.
                                model={k:v for k,v in model.items() if k!='renderer'}
                                model['schema']=1
                            prepared['source']=model
                        else:
                            xml=text_list.mark_vector(params.get('list_xmp',existing['layer']['xmp']))
                            model={**model,'layer':{**model['layer'],'xmp':xml}}
                            prepared['source']=model
                            prepared['legacy_vector_trial']=True
                    if model['schema']==3:
                        layout=params.get('layout',{})
                        if ('position' in params and prepared.get('table_position')!=params['position'] or
                                'align' in layout and model.get('align','left')!=layout['align'] or
                                any(key in layout and model['canvas'][key]!=layout[key] for key in ('width','height'))):
                            raise ValueError('请更新 Photoshop UXP 插件再保存表格布局')
                        if existing and existing['schema']==3:
                            canvas=existing['canvas']
                            prepared['before_pdf_bounds']=[0,0,canvas['width'],canvas['height']]
                        if appearance:model={**model,'style':appearance};prepared['source']=model
                    if (prepared.get('plain_conversion')!=conversion or
                            conversion is not None and (prepared.get('kind')!='smart-object' or model.get('schema')!=1 or
                            model.get('canvas')!=existing['canvas'] or text_object.read(prepared['before_xmp'])!=existing or
                            text_object.render_hash(prepared['before_xmp'])!=render or prepared.get('before_render')!=render)):
                        raise ValueError('文字对象或插件未确认转换，请更新插件后重新读取')
                    encoded=text_object.source(model)
                    if params.get('new_text') and prepared.get('kind')!='new-text':raise ValueError('新文字放置目标未确认')
                    xml=text_object.write('' if ready['prepared']['kind'] in ('new-table','new-text') else ready['prepared']['before_xmp'],model)
                    text_params=params.get('text_edit',params)
                    edit={key:text_params[key] for key in ('origins','typography','typography_runs','list_layout') if key in text_params}
                    if existing and existing['schema'] in (1,2):
                        edit['original_text']=existing['layer']['text']['textKey']
                        edit['previous_fallbacks']=text_object.font_fallbacks(ready['prepared']['before_xmp'],edit['original_text'])
                        ready['prepared']['before_pdf_bounds']=text_object.render_bounds(ready['prepared']['before_xmp'],existing['canvas'])
                    ready['prepared']['source_sha256']=hashlib.sha256(encoded).hexdigest()
                    from . import point_text_pdf
                    point_plan = (point_text_pdf.layout(model) if conversion is None and model['schema']==1 and not historical and in_place_fixture is None
                                  and not edit.get('previous_fallbacks') else None)
                    if model['schema']==2 and not legacy_list:raise ValueError('旧版文字对象显示身份未确认')
                    if point_plan or (legacy_list and native_list is None) or model['schema']==3:
                        started=public_started if public_started is not None else int(time.time()*1000)
                        if started>request['expires_at_ms']:raise ValueError('智能文字对象在开始排版前已过期；未提交修改')
                        pdf=folder/('text-object-'+request['id']+'.pdf')
                        if model['schema']==3:
                            from .table_pdf import render as render_table
                            render_table(model,pdf,progress,**({'table_layout':table_layout} if table_layout is not None else {}))
                            prepared['external_table']=True
                        elif _published_list_control is not None:
                            prepared['vector_pdf_sha256']=_published_list_control.write(pdf,model,prepared['before_render'])
                        elif legacy_list:
                            from .text_object_render import render as render_legacy
                            pdf=render_legacy({**model,'schema':2,'renderer':'list-v1'},folder,request['id'])
                            prepared['legacy_list_route']='edge-list-v1'
                            if model['schema']==1:
                                prepared['external_text_bounds']=[0,0,round(model['canvas']['width']),round(model['canvas']['height'])]
                        else:
                            previous=prepared.get('before_pdf_bounds')
                            if existing and not previous:
                                previous=[0,0,round(model['canvas']['width']),round(model['canvas']['height'])]
                            options={}
                            if isinstance(point_plan,(point_text_pdf.PointPlan,point_text_pdf.BoxPlan)):
                                import pywintypes
                                # This is the COM instance checked against the active Photoshop process.
                                try:
                                    installed=Path(application.Path)
                                    if installed.is_absolute():
                                        options['directory']=installed/'Required/PDFL/Resource/Fonts'
                                except (AttributeError,OSError,TypeError,ValueError,pywintypes.com_error):
                                    pass  # System faces and the Photoshop compositor are still available.
                            bounds=point_text_pdf.render(model,point_plan,pdf,previous,progress,**options)
                            if bounds:
                                prepared['external_text_bounds']=bounds
                            else:
                                pdf=None
                        if pdf:
                            prepared.update(render_started_ms=started,render_finished_ms=int(time.time()*1000))
                except FileExistsError:
                    raise  # An existing identity never becomes a new preflight failure.
                except (ValueError,KeyError,TypeError,OSError) as error:
                    return reject(error)
                options={'in_place_fixture':in_place_fixture} if in_place_fixture is not None else {}
                result=invoke(application,folder,{**request,'edit':edit,**options},ready,model,xml,progress=progress)
                if progress:progress('正在核对 Photoshop 回执')
                return result
            try:
                response=self.transport.call('set_label',command='text.object',target=self._captured_target,text=dispatch,native_preview=BoundScript(call,native),
                    **({'list_v1_mixed_fixture':True} if fixture_edit else {}),
                    **({'object_proof':True,'proof_scale':proof_scale} if proof_scale is not None else {}),
                    **({'proof_isolated':True} if proof_isolated else {}),
                    **({'proof_history':proof_history} if proof_history is not None else {}))
                if proof_scale is not None:
                    from .text_canvas import staged_frame
                    pending=self.transport.pending.value
                    if not pending or pending['id']!=response.get('id'):raise RuntimeError('矢量草稿读取会话已改变')
                    proof_frame=staged_frame(Path(pending['folder']),response,self._captured_target,scale=proof_scale,isolated=proof_isolated)
                value=validate(response.get('layer_context'),self._captured_app);self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(response['result'])
            finally:
                call.close()
                self._uxp_worker_active=False
        try:
            result=await self._execute_task('text.proof' if proof_scale is not None else 'text.object',before_dispatch,
                                            capture=lambda:self._bind_menu_target(target,focus_guard=guard),execute=write)
            if proof_frame:result['frame']=proof_frame
            return result
        except BaseException:
            if proof_frame:proof_frame[0].close()
            raise

    async def execute_shape(self, params, before_dispatch=None, frozen_target=None, preview=None, _stability_run=None, focus_guard=None):
        from .shape_paint import parameters
        params=parameters(params)
        if self.execution_guard:self.execution_guard()
        def write(action):
            self.transport.task_id=self._active_task_id;self._uxp_worker_active=True
            call=None
            try:
                sync_view=False
                extended_view=False
                redraw_effect=False
                native=None;command='shape.preview' if preview else 'shape.paint'
                if preview:
                    heartbeat=read_heartbeat(self.transport.folder)
                    caps=UxpCapabilities.from_heartbeat(heartbeat)
                    extended_view=(caps.executor or ()) >= (0,3,308)
                    if gradient_view_candidate(heartbeat,preview,params) and (
                            extended_view or loaded_gradient_view(getattr(preview,'owner_hwnd',None))):
                        sync_view=True
                    if not sync_view and not _stability_run:
                        if menu_gradient_view(self.transport,heartbeat,preview,self._captured_target,params):
                            sync_view=True
                    redraw_effect=(getattr(preview,'effect_index',None) is not None and not sync_view and
                                   caps.redraw_document and
                                   version(heartbeat.get('probe_version'))>=(0,3,271))
                    if getattr(preview,'prepared',False) is True and (
                            not sync_view or (caps.executor or ()) < (0,3,227)):
                        raise RuntimeError('渐变准备期间原生预览不可用，未启动旧版预览')
                    if getattr(preview,'effect_index',None) is not None and not sync_view and not redraw_effect:
                        raise RuntimeError('叠加渐变视口不受支持，已保留草稿')
                    if legacy_preview_available(heartbeat) and not sync_view:
                        # Bind the COM instance before the UXP preparation. A host
                        # restart can only invalidate this proxy, never attach a
                        # later process that might reuse document/layer IDs.
                        owner=getattr(preview,'owner_hwnd',None)
                        if type(owner) is int and owner:
                            import win32process
                            pid=win32process.GetWindowThreadProcessId(owner)[1]
                            if not pid:raise RuntimeError('无法核对 Photoshop 窗口')
                            call=ComCall.isolated('native',pid)
                        else:
                            call=ComCall.isolated('native')
                        from .legacy_preview import invoke
                        # Only the dedicated gradient dock can rely on Photoshop's
                        # normal end-of-script repaint. Never change the UXP envelope.
                        overlay = getattr(preview, 'gradient_overlay', False) is True
                        native=BoundScript(call,lambda application,folder,request,ready:invoke(application,folder,
                            {**request, 'gradient_overlay': True} if overlay else request,ready))
                        command='shape.legacy.preview'
                # Versioned handshake: UXP may reuse the observed expectation
                # only when this executor performs an exact fresh native
                # baseline check before history or writes. Old plugins ignore
                # this field and retain their complete preparation.
                native_contract={'native_batch_validation':2} if native and params.get('mask_batch') else {}
                if sync_view:
                    native_contract['gradient_view_v1']=True
                    if extended_view:
                        native_contract['gradient_view_extended_v1']=True
                        # A loaded .8li can still fail with a modal disk error.
                        # Select the verified pulse before publishing the first
                        # paint for both the dock and the inline editor.
                        native_contract['gradient_view_pulse_v1']=True
                    if getattr(preview,'menu_gradient_view',False) is True and _menu_shape_view(UxpCapabilities.from_heartbeat(heartbeat),params):
                        native_contract['shape_view_v1']=True
                    preview.native_view=True
                    preview.pause_rotation=(UxpCapabilities.from_heartbeat(heartbeat).executor or ()) >= (0,3,232)
                if (sync_view or redraw_effect) and getattr(preview,'effect_index',None) is not None:
                    native_contract['effect_index']=preview.effect_index
                    if getattr(preview,'effect_stack',None) is not None:native_contract['effect_stack_v1']=True
                    if getattr(preview,'multi_edit',False) is True:native_contract['multi_edit']=True
                    if getattr(preview,'can_reorder',False) is True:native_contract['reorder']=True
                response=self.transport.call('set_label',preview=preview,native_preview=native,command=command,target=self._captured_target,paint=params,**native_contract,**({'stability_run':_stability_run} if _stability_run else {}))
                value=validate(response.get('layer_context'),self._captured_app)
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(response['result'])
            finally:
                if call:call.close()
                self._uxp_worker_active=False
        capture=self._capture_target
        if frozen_target is not None:
            capture=(lambda:self._bind_batch_mask_target(frozen_target)) if params.get('mask_batch') else (lambda:self._bind_menu_target(frozen_target,**({'focus_guard':focus_guard} if focus_guard else {})))
        if _stability_run:capture=lambda:self._capture_stability(_stability_run)
        return await self._execute_task('shape.paint',before_dispatch,capture=capture,execute=write,interactive=preview is not None)

    async def execute_gradient_effect(self, revision, gradient, *, frozen_target, focus_guard, before_dispatch, effect_index=0,effect_changes=None,effect_order=None,effect_stack=None):
        from .shape_paint import paint
        gradient=paint(gradient)
        if (not isinstance(revision,str) or not revision.startswith('effect-') or len(revision)>128 or
                gradient['kind']!='gradient' or gradient['enabled'] is not True):
            raise ValueError('无效的叠加渐变草稿')
        payload={'revision':revision,'gradient':gradient}
        if effect_stack is not None:
            from .mask_preview import checked_effect_stack
            if effect_index or effect_changes or effect_order:raise ValueError('渐变叠加编辑协议冲突')
            payload['stack']=[] if effect_stack==[] else checked_effect_stack(effect_stack)
        if effect_order is not None:
            from .mask_preview import checked_effect_order
            payload['order']=checked_effect_order(effect_order)
        if effect_index:payload['index']=effect_index
        if effect_changes:
            changes=[]
            used={effect_index}
            for item in effect_changes:
                index=item.get('index') if isinstance(item,dict) else None
                if type(index) is not int or not 0<=index<32 or index in used:
                    raise ValueError('无效的叠加渐变位置')
                used.add(index)
                fill=paint(item.get('gradient'))
                if fill['kind']!='gradient' or fill['enabled'] is not True:
                    raise ValueError('无效的叠加渐变草稿')
                changes.append({'index':index,'gradient':fill})
            payload['changes']=changes
        if self.execution_guard:self.execution_guard()
        def write(action):
            focus_guard()
            self.transport.task_id=self._active_task_id;self._uxp_worker_active=True
            try:
                response=self.transport.call('set_label',command=action,target=self._captured_target,
                                             effect_gradient=payload)
                value=validate(response.get('layer_context'),self._captured_app)
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(response['result'])
            finally:self._uxp_worker_active=False
        return await self._execute_task('gradient.effect',before_dispatch,
                                        capture=lambda:self._bind_menu_target(frozen_target,focus_guard=focus_guard),execute=write)

    async def execute_gradient_map(self, payload, *, frozen_target, focus_guard, before_dispatch):
        from . import gradient_map

        gradient_map.request_data(payload,frozen_target,frozen_target.get('session'))
        if (not gradient_map.trial_enabled() or
                not UxpCapabilities.from_status(self._status_snapshot()).gradient_map_commit):
            raise RuntimeError('当前 Photoshop 或 UXP 未通过渐变映射写入核验')
        if self.execution_guard:self.execution_guard()

        def write(action):
            focus_guard()
            self.transport.task_id=self._active_task_id
            self._uxp_worker_active=True
            try:
                response=self.transport.call('set_label',command=action,target=self._captured_target,gradient_map=payload)
                value=validate(response.get('layer_context'),self._captured_app)
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(response['result'])
            finally:
                self._uxp_worker_active=False

        return await self._execute_task(gradient_map.COMMAND,before_dispatch,
                capture=lambda:self._bind_menu_target(frozen_target,focus_guard=focus_guard),execute=write)

    async def execute_gradient_paste(self, clipboard, before_dispatch):
        if self.execution_guard:self.execution_guard()
        def write(action):
            if self.focus_guard:self.focus_guard()
            self.transport.task_id=self._active_task_id;self._uxp_worker_active=True
            try:
                response=self.transport.call('set_label',command=action,target=self._captured_target,gradient=clipboard)
                value=validate(response.get('layer_context'),self._captured_app)
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps(response['result'])
            finally:self._uxp_worker_active=False
        return await self._execute_task('gradient.pasteLayers',before_dispatch,capture=self._capture_target,execute=write)

    def _capture_stability(self, run):
        target=self.transport.call('inspect',stability_run=run)['stability']['target']
        from .operation_target import validate_target
        validate_target(target)
        self._captured_app=target['session'];self._captured_target=dict(target)
        return dict(target)

    async def execute_stability(self, run, step, before_dispatch=None, **values):
        """Internal owned-fixture operations; never exposed as arbitrary actions."""
        if self.execution_guard:self.execution_guard()
        def capture():
            if step=='fixture':
                self._captured_target=self.transport.call('inspect')['target']
                return dict(self._captured_target)
            return self._capture_stability(run)
        def execute(_):
            self.transport.task_id=self._active_task_id;self._uxp_worker_active=True
            try:
                response=self.transport.call('set_label',command='stability.internal',stability_run=run,
                    test_step=step,target=self._captured_target,**values)
                value=validate(response.get('layer_context'),response.get('session'))
                self.layer_context=value if fresh(value) else unavailable()
                return json.dumps({'result':response['result'],'timings_ms':response.get('timings_ms',{})})
            finally:self._uxp_worker_active=False
        return await self._execute_task('stability.internal',before_dispatch,capture=capture,execute=execute)

    def _capture_new_target(self):
        if self.document_guard:self.document_guard()
        target=self.transport.call('inspect').get('target')
        if not isinstance(target,dict) or 'document_ids' not in target:
            raise RuntimeError('最近预设新建需要更新并重新加载 UXP 0.3.2')
        self._captured_target=target
        return dict(target)

    def _execute_new_document(self, preset):
        if self.document_guard:self.document_guard()
        self.transport.task_id=self._active_task_id
        self._uxp_worker_active=True
        try:return json.dumps(self.transport.call('new_document',target=self._captured_target,preset=preset)['result'])
        finally:self._uxp_worker_active=False

    async def execute_recent(self, preset, before_dispatch=None):
        if self.execution_guard:self.execution_guard()
        return await self._execute_task('document.recent',before_dispatch,
            capture=self._capture_new_target,execute=lambda action:self._execute_new_document(preset))

    async def restore_tab_chrome(self):
        """Ensure Photoshop's Window > Options and Window > Tools checkboxes are checked."""
        _, heartbeat = await asyncio.to_thread(self._observe_transport)
        if version(heartbeat.get('probe_version')) < TAB_CHROME_VERSION:
            raise RuntimeError('自动勾选选项/工具栏需要 UXP 0.3.272 或更高版本')
        response = await asyncio.to_thread(self.transport.call, 'inspect', restore_tab_chrome=True,
                                           expected_session=heartbeat['session'], timeout=3.0)
        result = response.get('tab_chrome')
        if not isinstance(result, dict) or result.get('checked') is not True:
            raise RuntimeError('未收到 Photoshop 选项/工具栏状态回执')
        return result

    def replace_scripts(self,scripts):
        # Existing script-package UI stays readable; JSX never controls UXP.
        self.scripts=dict(scripts)
