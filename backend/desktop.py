"""Scoped Photoshop hotkeys and a separate C++ Dear ImGui menu process."""
import ctypes
import copy
from ctypes import wintypes as W
import logging
import math
import os
from pathlib import Path
import subprocess
import threading
import time
import secrets
import json
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from functools import wraps
from .window_icons import WindowIcons, TRAY_ICON_PATH, TRAY_UPDATE_ICON_PATH, show_update_banner
from .version import APP_VERSION
from .settings import DEFAULTS, KEYS, chord, ALIASES, MODIFIERS
from .paths import ROOT, runtime_dir, overlay_command, hotkey_host_command, hotkey_host_present, menu_host_present
from .plugin_data_watcher import PluginDataSignal
from .panel_context import PanelContext, panel_flags
from .win32_types import process_api
from .layer_context import fresh
from .wall_clock import wall_time_ms, wall_time_ns
from .gradient_map import menu_target as gradient_map_menu_target, trial_enabled as gradient_map_trial
from .shared_gradient_map import SharedMapHost, SharedMapIpc, SharedMapNotSent, trial_enabled as shared_map_trial

TITLE = "151500px-menu - Actions"
MAX_CONTEXT_PACKET_BYTES = 256 * 1024
TAB_QUEUE_DEADLINE_MS = 1000  # tabQueueDeadlineMs in FrameKeyProtocol.h


class CopyData(ctypes.Structure):
    _fields_ = [('tag', ctypes.c_size_t), ('size', W.DWORD), ('data', ctypes.c_void_p)]


def window_transition(method):
    @wraps(method)
    def call(self, *args, **kwargs):
        with self.window_lock:
            return method(self, *args, **kwargs)
    return call


def per_monitor_dpi(method):
    @wraps(method)
    def call(self,*args,**kwargs):
        user=ctypes.WinDLL('user32',use_last_error=True)
        user.SetThreadDpiAwarenessContext.argtypes,user.SetThreadDpiAwarenessContext.restype=[W.HANDLE],W.HANDLE
        previous=user.SetThreadDpiAwarenessContext(W.HANDLE(-4))
        try:return method(self,*args,**kwargs)
        finally:
            if previous:user.SetThreadDpiAwarenessContext(previous)
    return call


def shape_editor_allowed(panel, shape, hold, context=None):
    context=context or {}
    from .shape_paint import editor_matches
    return bool(hold and shape.get('available') is True and panel.get('kind')=='layers' and not panel.get('input_focused')
                and editor_matches(shape,context)
                and not context.get('locked') and not context.get('background'))


def process_parent(pid):
    """Windows venv python.exe can launch a second Python process."""
    kernel, Entry = process_api()
    snapshot = kernel.CreateToolhelp32Snapshot(2,0)
    if snapshot == ctypes.c_void_p(-1).value:
        return None
    try:
        entry = Entry()
        entry.size = ctypes.sizeof(entry)
        more = kernel.Process32FirstW(snapshot,ctypes.byref(entry))
        while more:
            if entry.pid == pid:
                return entry.parent
            more = kernel.Process32NextW(snapshot,ctypes.byref(entry))
        return None
    finally:
        kernel.CloseHandle(snapshot)


class KeyState:
    def __init__(self, shortcuts=None):
        self.held = set()
        self.consumed = set()
        self.pending_toggle = None
        self.toggle_used = False
        self.configure(shortcuts or DEFAULTS["shortcuts"])

    def configure(self, shortcuts):
        if getattr(self, "shortcuts", None) == shortcuts:
            return
        self.shortcuts = dict(shortcuts)
        self.bindings = {name: chord(value) for name, value in shortcuts.items()}

    def event(self, key, down, scoped):
        key = ALIASES.get(key, key)
        repeated = key in self.held
        self.held.add(key) if down else self.held.discard(key)
        if not down and key in self.consumed:
            self.consumed.discard(key)
            if key == self.pending_toggle:
                action = "hold_release" if scoped and not self.toggle_used else "hold_cancel"
                self.pending_toggle = None
                return True, action
            return True, None
        if not scoped or not down:
            return bool(down and key in self.consumed), None
        matches = [(name, keys) for name, keys in self.bindings.items()
                   if keys and keys[-1] == key and set(keys).issubset(self.held)
                   and (self.held & MODIFIERS) == (set(keys) & MODIFIERS)]
        if matches:
            name, _ = max(matches, key=lambda item: len(item[1]))
            self.consumed.add(key)
            if name == "toggle":
                if not repeated:
                    self.pending_toggle, self.toggle_used = key, False
                    return True, "hold_begin"
                return True, None
            if self.pending_toggle is not None:
                self.toggle_used = True
            return True, None if repeated else name
        # Withhold Tab only if it is a configured combination prefix.
        if key == 9 and not self.held & MODIFIERS and any(9 in keys[:-1] for keys in self.bindings.values()):
            self.consumed.add(key)
            return True, None
        if self.pending_toggle is not None and key != self.pending_toggle:
            self.toggle_used = True
        return key in self.consumed, None


def panel_bounds(ps_rect, work_rect, cursor, width, height):
    left, top = max(ps_rect[0], work_rect[0]), max(ps_rect[1], work_rect[1])
    right, bottom = min(ps_rect[2], work_rect[2]), min(ps_rect[3], work_rect[3])
    if right <= left or bottom <= top:
        raise ValueError("Photoshop 窗口没有可用的显示区域")
    width, height = min(width, right-left), min(height, bottom-top)
    return max(left, min(cursor[0], right-width)), max(top, min(cursor[1], bottom-height)), width, height


def typeset_bounds(ps_rect, work_rect, scale):
    x,y,available_width,available_height=panel_bounds(
        ps_rect,work_rect,work_rect[:2],work_rect[2]-work_rect[0],work_rect[3]-work_rect[1])
    inset=min(round(12*scale),min(available_width,available_height)//12)
    return x+inset,y+inset,available_width-2*inset,available_height-2*inset


def keyboard_menu_anchor(cursor, rect, work):
    """Anchor a foreground keyboard invocation in the visible PS client."""
    left,top=max(rect[0],work[0]),max(rect[1],work[1])
    right,bottom=min(rect[2],work[2]),min(rect[3],work[3])
    if left>=right or top>=bottom:
        raise RuntimeError("Photoshop 工作区不在可见屏幕内")
    if left<=cursor[0]<right and top<=cursor[1]<bottom:
        return cursor
    return (left+right)//2,(top+bottom)//2


def pie_layout(ps_rect, work_rect, cursor, scale, home=False, color_editor=False, left_work=None, right_inset=None):
    width, height = round((920 if color_editor else 820 if home else 620)*scale), round((620 if color_editor else 440 if home else 500)*scale)
    # The color editor is left of the radial controls. Reserve asymmetric
    # space instead of forcing the mouse to the middle of the entire window.
    anchor = round(650*scale) if color_editor else round(270*scale) if home else width//2
    bounds = panel_bounds(ps_rect, work_rect, (cursor[0]-anchor, cursor[1]-height//2), width, height)
    if (not home and left_work and ps_rect[0] <= work_rect[0] == left_work[2]
            and cursor[0]-anchor < work_rect[0] and left_work[1] <= bounds[1]
            and bounds[1]+bounds[3] <= left_work[3]):
        work_rect = (left_work[0], *work_rect[1:])
        bounds = panel_bounds(ps_rect, work_rect, (cursor[0]-anchor, cursor[1]-height//2), width, height)
    editor_right = False
    if color_editor:
        side = min(round(230*scale), bounds[2]//2)
        anchor = max(side, min(anchor, bounds[2]-side))
        if cursor[0] < bounds[0]+anchor:
            bounds = panel_bounds(ps_rect, work_rect, (cursor[0]-side, cursor[1]-height//2), width, height)
            anchor, editor_right = side, True
    else:
        anchor = min(anchor,bounds[2]//2)
    if not home:
        inset = min(round(200*scale), anchor)
        right_limit = anchor if editor_right or right_inset is None else max(anchor, bounds[2]-math.ceil(right_inset*scale))
        anchor = max(inset, min(right_limit, cursor[0]-bounds[0]))
    return bounds, anchor, editor_right


def monitor_dpi(monitor):
    read = ctypes.WinDLL('shcore').GetDpiForMonitor
    read.argtypes = [W.HANDLE, ctypes.c_int, ctypes.POINTER(W.UINT), ctypes.POINTER(W.UINT)]
    read.restype = ctypes.c_long
    x, y = W.UINT(), W.UINT()
    if read(int(monitor), 0, ctypes.byref(x), ctypes.byref(y)) == 0 and x.value == y.value:
        return x.value
    return 0


def adjacent_left_work(work, bounds, dpi):
    import win32api
    for monitor, _, rect in win32api.EnumDisplayMonitors():
        if rect[2] != work[0]:continue
        adjacent = win32api.GetMonitorInfo(monitor)['Work']
        if adjacent[2] != work[0] or adjacent[1] > bounds[1] or adjacent[3] < bounds[1]+bounds[3]:continue
        if monitor_dpi(monitor) == dpi:
            return adjacent
    return None


def show_popup(gui, hwnd, owner, bounds, activate=True):
    """Showing an iconified GLFW viewport does not restore its render surface."""
    import win32con as c
    gui.SetWindowLong(hwnd, c.GWL_HWNDPARENT, owner)
    if gui.IsIconic(hwnd):
        gui.ShowWindow(hwnd, c.SW_RESTORE if activate else c.SW_SHOWNOACTIVATE)
    gui.SetWindowPos(hwnd, c.HWND_TOP, *bounds, c.SWP_SHOWWINDOW | (0 if activate else c.SWP_NOACTIVATE))


class Desktop:
    def __init__(self, url, notify, settings=None, runtime=None):
        self.url, self.notify = url, notify
        self.settings = settings or dict(DEFAULTS)
        self.runtime = Path(runtime) if runtime else runtime_dir()
        self.target = self.hwnd = None
        self.layer_tab_stage = None
        self.edit_activation = None
        self.visible = False
        self.hold_active = False
        self.menu_tools_active = False
        self.dimension_open = False
        self._dimension_binding = None
        self.text_tool_owner = self.text_tool_foreground = None
        self.typeset_open = False
        self.restore_pending = False
        self.menu_epoch = 0
        self.shape_draw = None
        self.canvas_shape_epoch = None
        self.menu_ack = 0
        self.cancelled_opening = 0
        self.opening_menu = None
        self.clipboard_mode = ""
        self.caps_tip_visible = False
        self.menu_context_requester=None
        self.gradient_window_warmup=None
        self.pie_right_inset=None
        self.canvas_pie_right_inset=None
        self.menu_context_pending=None
        self.menu_context_active=None
        self.menu_context_delivery={'phase':'idle'}
        self.menu_context_canceller=None
        self.document_caption = None
        self.caption_window = 0
        self.stop = threading.Event()
        self.icons = None
        self.process = None
        self.overlay_closing = None
        self.overlay_close_started = None
        self.photoshop_absent = False
        self._menu_presence=None
        self.overlay_can_idle = lambda: True
        self.pattern_pool = ThreadPoolExecutor(max_workers=1, thread_name_prefix='pattern-previews')
        self.pattern_future = None
        self.pattern_host_version = ''
        self.token = secrets.token_hex(24)
        self.message = "桌面功能未启动"
        self.native = None
        self.hook_health=None
        self.hook_repair=None
        self.hook_health_logged_at=0.0
        self.hook_health_reported_drops=0
        self.hook_deaf_restarts=deque(maxlen=8)
        self.hook_blocked=False
        self.hook_last_deaf=None
        self.hook_last_reconciled=None
        self.hook_last_missed_in_ps=None
        self.hook_integrity=None
        self._activation_log_sig=None
        self._activation_log_suppressed=0
        self._activation_log_at=0.0
        self._open_e2e_by_epoch={}
        self.slow_next_hook_streak=0
        self.slow_next_hook_peak_ms=0
        self.slow_next_hook_clear_streak=0
        self.slow_external_hook={'active':False,'peak_ms':0,'streak':0,'foreground_pid':None,'foreground_class':'','foreground_process':'','message':''}
        self.on_tray_warning=None
        from .process_integrity import HookEventLog
        self.hook_event_log=HookEventLog(self.runtime/'hook-events.jsonl',max_events=500)
        self.frame_host=0;self.frame_grants={};self.frame_grant_lock=threading.Lock()
        self.hotkey_events=deque(maxlen=64)
        self.hook_generation=0
        self.native_lock = threading.Lock()
        self.native_payload = None
        self.native_sequence=0
        self.native_applied_sequence=0
        self.native_applied=threading.Condition()
        self.preview_input_guard=None
        self.gradient_window=(0,0)
        self.menu_lock = threading.Lock()
        self.last_menu_status = None
        self.menu_document_host = None
        self.menu_thread = None
        self.menu_ready = threading.Event()
        self.shared_gradient_offer = False
        self.shared_map_ipc = SharedMapIpc(self._send_shared_map_packet, self._is_shared_map_peer,
                                           lambda hwnd: not self.gui.IsWindow(hwnd))
        self.window_lock = threading.RLock()
        self.panel_context = None
        self.input_language = None
        self.input_focus = None
        self.layer_context_provider=None
        self.layer_monitor=None
        self.layer_wake=PluginDataSignal()
        self.layer_context_watch_folder=None
        self.window_wake=threading.Event()
        self.status_changed=None
        self.photoshop_foreground=False
        self.layer_context={}
        self.menu_layer_context=None
        self.thumbnail_allowed=None
        self.thumbnail_window=None
        self.thumbnail_docked_window=None
        self.thumbnail_target=None
        self.thumbnail_generation=0
        self.thumbnail_read=None
        self.thumbnail_source=None
        self.thumbnail_next_read=0
        self.preview_hint_serial=0
        self.preview_hint_value={'type':'preview.pending','active':False}
        self.preview_hint_at=0

    def start(self):
        import win32gui
        self.gui = win32gui
        self.panel_context = PanelContext(win32gui)
        from .input_method import InputMethod
        from .input_focus import InputFocus
        self.input_focus=InputFocus(self)
        self.input_focus.thread.start()
        self.input_language=InputMethod(self)
        self.input_language.thread.start()
        self.icons = WindowIcons()
        self.ready = threading.Event()
        if not hotkey_host_present():
            raise RuntimeError("缺少 Windows 热键组件，请运行 tools/build-hotkey-host.ps1")
        if not menu_host_present():
            raise RuntimeError('缺少原生操作菜单组件，请运行 tools/build-menu-host.ps1')
        self._spawn_native()
        self.thread = threading.Thread(target=self._native_events, name="photoshop-hotkeys", daemon=True)
        self.thread.start()
        self.ready.wait(3)
        if not self.ready.is_set() or self.native.poll() is not None:
            raise RuntimeError("Windows 热键组件未能启动，请查看服务日志")
        # Start the monitor immediately so MenuHost warms up in parallel with
        # Tray/HTTP/ControlWindow instead of blocking cold startup for 0.5-2s.
        self.monitor = threading.Thread(target=self._monitor, name="photoshop-window", daemon=True)
        self.monitor.start()
        self.window_wake.set()
        if self.layer_context_provider:
            self.layer_monitor=threading.Thread(target=self._monitor_layer_context,name='photoshop-layer-cache',daemon=True)
            self.layer_monitor.start()

    def _spawn_native(self):
        with self.native_lock:
            if self.stop.is_set():
                return
            self.native = subprocess.Popen(hotkey_host_command("--parent", str(os.getpid())), stdin=subprocess.PIPE,
                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, encoding="utf-8",
                bufsize=1, creationflags=0x08000000)
            self.native_payload = None
            self.hook_health=None
            self.hotkey_events.clear()
            self.hook_generation+=1
        self._native_config()

    def _native_config(self):
        if not self.native or self.native.poll() is not None:
            return 0
        guard=self.preview_input_guard
        guarded=guard and not guard.get('release')
        reader=getattr(getattr(self,'input_focus',None),'shortcut_context',None)
        search=reader() if callable(reader) else {}
        value={"enabled": self.settings["enabled"],
            "text_input": bool(self.panel_context and (self.panel_context.current['kind'] == 'text' or self.panel_context.current.get('input_focused')) or
                               callable(reader) and (search.get('state')=='input' or not self.visible and search.get('state')!='non-input')),
            "color_editor": bool(self.visible and (getattr(self,'color_editor_active',False) or getattr(self,'menu_tools_active',False))),
            "menu_tools": bool(self.visible and getattr(self,'menu_tools_active',False)),
            "dimension_open": bool(self.visible and getattr(self,'dimension_open',False)),
            "search_non_input":search.get('state')=='non-input',
            "editor_input":bool(search.get('state')=='input' or (self.panel_context and (self.panel_context.current['kind'] == 'text' or self.panel_context.current.get('input_focused')))),
            "focus_input":search.get('state')=='input',
            "caps_text_input":bool(search.get('state')=='input' and search.get('caps_text_input')),
            "transform_tab":bool(search.get('transform_tab') and search.get('state')=='input' and
                                 self.panel_context and self.panel_context.current['kind']!='text' and
                                 not self.panel_context.current.get('input_focused')),
            "search_root":search.get('root',0),"search_focus":search.get('focus',0),"search_epoch":search.get('epoch',0),
            "diagnostic_trace": bool(getattr(self,"diagnostic_trace",False)),
            "remote_compatibility": self.settings.get("remote_compatibility",False),
            "ime_hook": self.settings.get("ime_hook",True),
            "shortcut_prefix": KEYS[self.settings.get("shortcut_prefix","capslock")],
            "shortcut_corner_tip": bool(self.settings.get("shortcut_corner_tip",True)),
            "right_click_open": False,
            "hwnd": self.hwnd or 0, "visible": self.visible,
            "preview_guard_owner":guard['owner'] if guarded else 0,
            "preview_guard_panel":guard['panel'] if guarded else 0,
            "bindings": {name: list(chord(value)) for name,value in self.settings["shortcuts"].items()}}
        thumbnail=getattr(self,'thumbnail_target',None) if not self.visible else None
        value['text_thumbnail']=thumbnail['config'] if thumbnail else [0,0,0,0]
        with self.native_lock:
            if self.stop.is_set() or not self.native or self.native.poll() is not None:
                return 0
            value['menu_ack']=getattr(self,'menu_ack',0)
            draw=getattr(self,'shape_draw',None)
            if draw and draw[:3]==(self.menu_epoch,self.target,self.hook_generation):
                value.update(shape_draw_epoch=draw[0],shape_draw_owner=draw[1],shape_draw_ready=draw[3])
            # Re-read guard ownership under the lock: a late monitor must
            # never re-arm a guard whose known terminal already requested release.
            guard=self.preview_input_guard
            guarded=guard and not guard.get('release')
            gradient_window,gradient_owner=self.gradient_window
            move_owner,move_epoch=getattr(self,'layer_move_binding',(0,0))
            value.update(layer_move_active=getattr(self,'layer_move_active',False),
                         layer_move_owner=move_owner,layer_move_epoch=move_epoch)
            value.update(preview_guard_owner=guard['owner'] if guarded else 0,
                         preview_guard_panel=guard['panel'] if guarded else 0,
                         gradient_window=gradient_window,gradient_owner=gradient_owner,
                         text_tool_owner=(self.text_tool_owner or 0) if self.visible else 0,
                         typeset_open=bool(self.visible and self.typeset_open))
            style=getattr(self,'native_style',None)
            if style and not self.visible and not guarded:
                for key,config in (('native_style',style.config),('native_selection',style.selection_config)):
                    if config and config['owner']==self.target:value[key]=config
            payload=json.dumps(value)
            if payload != self.native_payload:
                try:
                    self.native_sequence+=1
                    self.native.stdin.write(json.dumps({**value,'configuration_sequence':self.native_sequence}) + "\n")
                    self.native.stdin.flush()
                    self.native_payload = payload
                except (OSError, ValueError):
                    logging.exception("Native hotkey settings failed")
                    return 0
            return self.native_sequence

    def sync_native(self):
        # Called by the input observers as soon as a verdict changes. The hook
        # never waits for it; this only shortens the conservative window.
        self._native_config()

    def register_gradient_window(self, hwnd, owner):
        self.gradient_window = (hwnd, owner)
        sequence = self._native_config()
        with self.native_applied:
            ready = bool(sequence) and self.native_applied.wait_for(lambda:self.native_applied_sequence >= sequence, .5)
        if not ready:
            raise RuntimeError('渐变输入保护未就绪，本次未打开编辑器')

    def prepare_preview_input_guard(self,preview):
        owner=self.target
        hint=getattr(preview,'panel_hint',None) or (self.panel_context.current if self.panel_context else {})
        panel=self.panel_context.layer_list_window(hint.get('hwnd',0),owner) if self.panel_context else 0
        with self.window_lock:
            if self.mask_preview is not preview or owner!=self.target or not panel or not self._is_photoshop(owner):
                raise RuntimeError('图层点击保护未能识别列表；本次未开始预览')
            if self.preview_input_guard and self.preview_input_guard['preview'] is not preview:
                raise RuntimeError('上一项预览仍在收尾；本次未开始预览')
            self.preview_input_guard={'preview':preview,'owner':owner,'panel':panel,'epoch':preview.epoch,
                                      'terminal_check':getattr(preview,'execution_finished',None)}
        seq=self._native_config()
        with self.native_applied:
            ready=bool(seq) and self.native_applied.wait_for(lambda:self.native_applied_sequence>=seq,.5)
        if not ready:raise RuntimeError('图层点击保护未就绪；本次未开始预览')
        logging.info('Preview input guard armed: epoch=%s panel=%s sequence=%s',preview.epoch,panel,seq)

    def finish_preview_input_guard(self,preview,known=True,terminal_check=None):
        with self.window_lock:
            guard=self.preview_input_guard
            if not guard or guard['preview'] is not preview:return
            if not known:
                guard.update(unknown=True,terminal_check=terminal_check)
                self.preview_pending_feedback();return
            guard['release']=True
            guard.pop('unknown',None)
        seq=self._native_config()
        with self.native_applied:
            ready=bool(seq) and self.native_applied.wait_for(lambda:self.native_applied_sequence>=seq,.5)
        if ready:
            with self.window_lock:
                if self.preview_input_guard is guard:self.preview_input_guard=None
            logging.info('Preview input guard released: epoch=%s sequence=%s',preview.epoch,seq)
        self.preview_pending_feedback()

    def maintain_preview_input_guard(self):
        guard=self.preview_input_guard
        if not guard:return
        if not guard.get('release') and guard.get('terminal_check') and guard['terminal_check']():
            self.finish_preview_input_guard(guard['preview']);return
        if guard.get('release'):
            seq=self._native_config()
            if seq and self.native_applied_sequence>=seq:
                with self.window_lock:
                    if self.preview_input_guard is guard:self.preview_input_guard=None
        self.preview_pending_feedback()

    def refresh_hook_integrity(self):
        from .process_integrity import collect_integrity_report
        from .uxp_management import photoshop_process_ids
        try:
            ps_pids = photoshop_process_ids()
        except OSError:
            ps_pids = ()
        hotkey_pid = self.native.pid if self.native and self.native.poll() is None else None
        menu_pid = self.process.pid if self.process and self.process.poll() is None else None
        report = collect_integrity_report(os.getpid(), hotkey_pid, menu_pid, ps_pids)
        previous = self.hook_integrity
        self.hook_integrity = report
        if report.get('mismatch') and (not previous or not previous.get('mismatch')):
            self.hook_event_log.append('hook.integrity_mismatch',
                                       hotkey=report.get('hotkey'), photoshop=report.get('photoshop'),
                                       message=report.get('message', ''))
            logging.warning('Hook integrity mismatch: %s', report.get('message'))
        return report

    def _native_events(self):
        while not self.stop.is_set():
            self._read_native_events()
            self.ready.clear()
            self.frame_host = 0
            if self.stop.is_set():
                break
            old = self.native
            exit_code = old.poll()
            if exit_code is None:
                old.terminate()
                try:
                    exit_code = old.wait(3)
                except subprocess.TimeoutExpired:
                    exit_code = None
            old.stdin.close()
            old.stdout.close()
            now = time.monotonic()
            if exit_code == 4:
                self.hook_deaf_restarts.append(now)
                while self.hook_deaf_restarts and now - self.hook_deaf_restarts[0] > 60.0:
                    self.hook_deaf_restarts.popleft()
                self.hook_event_log.append('hook.restart', reason='deaf-level-2', exit_code=4,
                                           recent_count=len(self.hook_deaf_restarts))
                if len(self.hook_deaf_restarts) >= 3:
                    integrity = self.refresh_hook_integrity()
                    self.hook_blocked = True
                    self.message = integrity.get('message') or '快捷键通道被系统阻止'
                    self.hook_event_log.append('hook.deaf_blocked', restarts_in_60s=len(self.hook_deaf_restarts),
                                               integrity_ok=integrity.get('ok'), message=self.message)
                    logging.error('Native hotkey blocked after %d deaf restarts in 60s: %s (retrying in 30s)',
                                  len(self.hook_deaf_restarts), self.message)
                    if self.status_changed:
                        self.status_changed()
                    self.hook_deaf_restarts.clear()
                    if self.stop.wait(30):
                        break
            else:
                self.hook_event_log.append('hook.restart', reason='process-exited', exit_code=exit_code)
            self.message = "热键进程已停止，正在自动恢复"
            logging.error("Native hotkey process stopped (exit=%s); restarting", exit_code)
            delay = 1
            while not self.stop.wait(delay):
                try:
                    self._spawn_native()
                    if exit_code == 4 and (self.settings.get('shortcuts') or {}).get('toggle') == 'tab':
                        self.notify({'action': 'ui.restore_tab_chrome', 'params': {'reason': 'deaf-restart'}})
                    break
                except OSError:
                    logging.exception("Native hotkey restart failed")
                    delay = min(delay * 2, 30)

    def _refresh_native_foreground(self):
        foreground=self._is_photoshop(self.gui.GetForegroundWindow())
        if foreground==self.photoshop_foreground:return
        self.photoshop_foreground=foreground
        if foreground and (not self.hook_integrity or not self.hook_integrity.get('photoshop')):
            try:self.refresh_hook_integrity()
            except Exception:logging.debug('Foreground hook integrity check skipped',exc_info=True)
        self.layer_wake.set()
        self.window_wake.set()
        if self.status_changed:self.status_changed()

    def _native_style_result(self,event):
        selecting=event.get('type')=='layer.direct'
        logging.info('Native %s receipt %s','layer' if selecting else 'style',json.dumps({k:v for k,v in event.items() if k!='grant'},separators=(',',':')))
        outcome=event['outcome']
        owner=event['owner']
        if outcome=='verified':
            self.layer_wake.set()
        if self.visible or self.target!=owner or self.gui.GetForegroundWindow()!=owner:return
        if outcome in ('legacy','unavailable'):
            self.notify({'action':'style.preflight','params':event})
            return
        messages={'verified':'已粘贴图层样式','busy':'操作进行中，请稍后再试',
                  'locked':'请先解锁目标图层或父组','restored':'未通过粘贴核验，已确认原样式',
                  'unknown':'粘贴结果待确认，已暂停写入，请勿重复粘贴'}
        if selecting:
            if outcome=='verified':return
            messages.update(restored='未能选择相邻图层，已确认原选区',unknown='选层结果待确认，已暂停写入')
        fallback='焦点或图层已变化，未选层' if selecting else '目标或焦点已改变，未粘贴样式'
        try:self.clipboard_feedback(owner,messages.get(outcome,fallback))
        except Exception:logging.exception('Native style feedback unavailable')

    def _read_native_events(self):
        try:
            for line in self.native.stdout:
                event = json.loads(line)
                if event.get('type') in ('caps.trace','trigger.trace','search.trace'):
                    from .diagnostics import key_evidence
                    self.hotkey_events.append(key_evidence(event))
                if event.get("type") == "ready":
                    self.hook_blocked = False
                    self.message = "C++ / Win32 原生热键 · 仅 Photoshop 前台生效"
                    self.frame_host=event.get('frame_hwnd',0)
                    with self.frame_grant_lock:self.frame_grants.clear()
                    self.ready.set()
                    if self.input_language:self.input_language.activity()
                    if self.input_focus:self.input_focus.invalidate(event.get('input_epoch',0))
                    try:self.refresh_hook_integrity()
                    except Exception:logging.debug('Initial hook integrity check skipped',exc_info=True)
                elif event.get('type') == 'panel.click':
                    if self.panel_context:
                        self.panel_context.record_click(event['hwnd'], event['root'])
                        owner,epoch=getattr(self,'layer_move_binding',(0,0))
                        # The Photoshop frame itself handles moving the window.
                        # Canvas, tool and panel children retain their action guards.
                        if owner and event['hwnd']!=owner and self.panel_context.describe(event['hwnd'],owner)!='layers':
                            self.notify({'action':'layer.move.cancel','params':{'epoch':epoch}})
                    if self.input_language:self.input_language.click(event['hwnd'],event['root'])
                    if self.input_focus:self.input_focus.click(event['hwnd'],event['root'],event.get('input_epoch'))
                elif event.get('type') == 'layer.tab':
                    self.notify({'action':'layer.tab','params':event})
                elif event.get('type') == 'text.thumbnail':
                    logging.info('Native text thumbnail consumed: %s',event['identity'])
                    self.notify({'action':'text.thumbnail','params':event})
                elif event.get('type') in ('style.direct','layer.direct'):
                    self._native_style_result(event)
                elif event.get('type') == 'text.thumbnail.trace':
                    logging.info('Native text thumbnail click: %s',event)
                elif event.get('type') == 'input.language.protect':
                    if self.input_language:self.input_language.protect()
                    if self.input_focus:self.input_focus.protect(event.get('input_epoch'))
                elif event.get('type') == 'input.language.activity':
                    if event.get('returned_from_menu'):
                        self.cut_menu_return=(event['returned_from_menu'],event['hwnd'],event['input_epoch'])
                    if event.get('hwnd'):self._refresh_native_foreground()
                    if self.input_language:self.input_language.activity()
                    if self.input_focus:
                        if event.get('hwnd'):self.input_focus.focus_changed(event['hwnd'],event.get('input_epoch'))
                        else:self.input_focus.activity(event.get('input_epoch'))
                elif event.get('type') == 'input.language.edit_end':
                    if self.input_language:self.input_language.edit_end()
                    if self.input_focus:self.input_focus.edit_end(event.get('input_epoch'))
                elif event.get("type") == "action":
                    if event['action']=='recover_tab':
                        route={1:'queue',2:'keyboard',3:'secondary',4:'reclassified',5:'activation'}.get(event.get('tab_route'),'unknown')
                        self.hook_event_log.append('tab.recovery_requested',route=route)
                    logging.info('Native hook action: %s cursor=%s', event['action'], event.get('cursor'))
                    if event.get('action') in ('layer.frame','view.screenMode') and event.get('native_non_input') is True:
                        with self.frame_grant_lock:
                            self.frame_grants[event.get('frame_id')]=dict(event.get('input_guard') or {})
                            while len(self.frame_grants)>8:self.frame_grants.pop(next(iter(self.frame_grants)))
                    args={key:event[key] for key in ('action','cursor','input_guard','frame_id','frame_solo','event_tick_ms','menu_request') if key in event}
                    # The dispatcher may still be constructing this popup.
                    # Record intent before the queued pin can take focus.
                    if event['action']=='hide' and event.get('menu_request'):
                        self.cancelled_opening=event['menu_request']
                    if event['action']=='layer.move.cancel' and 'move_epoch' in event:
                        args['params']={'epoch':event['move_epoch']}
                    self.notify(args if len(args)>1 else event['action'])
                elif event.get('type') == 'trigger.trace':
                    from collections import deque
                    if not hasattr(self,'trigger_events'):self.trigger_events=deque(maxlen=64)
                    if getattr(self,'diagnostic_trace',False):self.trigger_events.append(event)
                    logging.info('Configured menu trigger decision: %s',event)
                elif event.get('type') == 'search.trace':
                    if self.input_focus:self.input_focus.report['last_search_trace']=event
                    logging.info('Native F input guard decision: %s',event)
                elif event.get('type') == 'caps.trace':
                    logging.info('CapsLock hook decision: %s', event)
                elif event.get('type') == 'hook.health':
                    self._process_hook_health(event)
                elif event.get('type') == 'hook.renewed':
                    self._hook_receipt(event)
                elif event.get('type') == 'hook.reconciled':
                    self.hook_last_reconciled = self.hook_event_log.append(
                        'hook.reconciled', key=event.get('key'), count=event.get('count'),
                        duration_ms=event.get('duration_ms'), reason=event.get('reason', ''))
                    logging.warning('Native hook state reconciled: %s', event)
                elif event.get('type') == 'hook.deaf':
                    self.hook_last_deaf = self.hook_event_log.append(
                        'hook.deaf', level=event.get('level'),
                        unmatched_count=event.get('unmatched_count'),
                        duration_ms=event.get('duration_ms'),
                        pid=event.get('pid'), window_class=event.get('window_class', ''),
                        process_scope=event.get('process_scope'),
                        next_hook_peak_us=event.get('next_hook_peak_us'),
                        renew_ok=event.get('renew_ok'))
                    logging.warning('Native hook deafness detected: %s', event)
                    if (self.settings.get('shortcuts') or {}).get('toggle') == 'tab':
                        self.notify({'action': 'ui.restore_tab_chrome', 'params': {'reason': 'hook.deaf'}})
                elif event.get('type') == 'hook.missed_in_ps':
                    self.hook_last_missed_in_ps = self.hook_event_log.append(
                        'hook.missed_in_ps', vk=event.get('vk', 20), key_time_ms=event.get('key_time_ms'),
                        pid=event.get('pid'), window_class=event.get('window_class', ''),
                        next_hook_peak_us=event.get('next_hook_peak_us'),
                        renew_requested=event.get('renew_requested'))
                    logging.warning('Photoshop UI thread observed unclaimed key (H-10/D-1): %s', event)
                    if event.get('vk') == 9 and (self.settings.get('shortcuts') or {}).get('toggle') == 'tab':
                        self.notify({'action': 'ui.restore_tab_chrome', 'params': {'reason': 'hook.missed_in_ps'}})
                    if callable(self.status_changed):
                        self.status_changed()
                elif event.get('type') == 'tab.chrome_check':
                    if (self.settings.get('shortcuts') or {}).get('toggle') == 'tab':
                        self.notify({'action': 'ui.restore_tab_chrome', 'params': {'reason': event.get('reason', 'shift_tab')}})
                elif event.get('type') == 'caps.tip':
                    self.update_shortcut_tip(bool(event.get('visible')))
                elif event.get('type') == 'caps.restore':
                    self.hook_event_log.append('hook.caps_restore_sent', pid=event.get('pid'),
                                               sent=event.get('sent'), toggle_before_send=event.get('toggle_before_send'))
                    if event.get('sent') != 2:
                        logging.warning('CapsLock restore input incomplete, no retry: %s', event)
                elif event.get('type') == 'caps.state':
                    logging.info('CapsLock system state: %s', event)
                    if (event.get('process_scope') and not event.get('baseline') and
                            not event.get('owned') and not event.get('intentional') and
                            event.get('toggle_on') != event.get('previous')):
                        self.hook_event_log.append('hook.caps_leaked', pid=event.get('pid'),
                                                   toggle_on=event.get('toggle_on'), tracked_down=event.get('tracked_down'))
                elif event.get('type') == 'activation.trace':
                    sig = (event.get('allowed'), event.get('active'), event.get('taskbar_switching'), event.get('window_class'))
                    now_m = time.monotonic()
                    if sig != self._activation_log_sig or now_m - self._activation_log_at >= 60.0:
                        if self._activation_log_suppressed:
                            logging.info('Photoshop activation click (suppressed=%d): %s', self._activation_log_suppressed, event)
                        else:
                            logging.info('Photoshop activation click: %s', event)
                        self._activation_log_sig = sig
                        self._activation_log_suppressed = 0
                        self._activation_log_at = now_m
                    else:
                        self._activation_log_suppressed += 1
                elif event.get('type') == 'activation.foreground':
                    self.activation_snapshot=event
                    # A click can activate Photoshop before its IME activity
                    # arrives. Refresh the thumbnail's target on this event.
                    self._refresh_native_foreground()
                    logging.info('Photoshop activation foreground: %s', event)
                elif event.get("type") == "configured":
                    with self.native_applied:
                        self.native_applied_sequence=max(self.native_applied_sequence,event.get('configuration_sequence',0))
                        self.native_applied.notify_all()
                    logging.debug("Native hotkey settings acknowledged")
                else:
                    logging.error("Native hotkey error: %s", event)
        except Exception:
            logging.exception("Native hotkey event stream failed")

    def _hook_receipt(self,event):
        request=self.hook_repair
        if (request and request['host'] is self.native and type(event.get('request_id')) is int
                and request['id']==event['request_id'] and not request['done'].is_set()
                and type(event.get('attempted')) is bool and type(event.get('ok')) is bool):
            request['result']=('held' if not event['attempted'] else 'renewed' if event['ok'] else 'failed')
            request['done'].set()

    def request_hook_renew(self):
        """Only a correlated reply from the current host confirms a renewal."""
        if not self.native_lock.acquire(timeout=.2):return 'busy'
        try:
            host=self.native
            if not host or host.poll() is not None or not host.stdin or not self.ready.is_set():
                return 'offline'
            previous=self.hook_repair
            if previous and previous['host'] is host and not previous['done'].is_set():
                return 'unknown'
            request={'id':secrets.randbelow(0x7fffffff)+1,'host':host,'done':threading.Event()}
            self.hook_repair=request
            try:
                host.stdin.write(json.dumps({'renew_hooks':True,'request_id':request['id']})+'\n')
                host.stdin.flush()
            except (OSError,ValueError):
                logging.warning("Explicit hook renewal request failed", exc_info=True)
                return 'unknown'
        finally:
            self.native_lock.release()
        if not request['done'].wait(2):return 'unknown'
        if host is not self.native or host.poll() is not None:return 'offline'
        if request['result']=='renewed':
            if self.input_focus:self.input_focus.refresh()
            if self.input_language:self.input_language.wake.set()
            self.window_wake.set()
        return request['result']

    def _foreground_summary(self):
        info = {'pid': None, 'window_class': '', 'process': ''}
        try:
            import ctypes as _c
            import win32gui, win32process
            hwnd = win32gui.GetForegroundWindow()
            if not hwnd:
                return info
            info['window_class'] = win32gui.GetClassName(hwnd) or ''
            _, pid = win32process.GetWindowThreadProcessId(hwnd)
            info['pid'] = int(pid) if pid else None
            if pid:
                k32 = _c.windll.kernel32
                handle = k32.OpenProcess(0x1000, False, pid)
                if handle:
                    try:
                        buf = _c.create_unicode_buffer(1024)
                        size = _c.c_ulong(len(buf))
                        if k32.QueryFullProcessImageNameW(handle, 0, buf, _c.byref(size)):
                            info['process'] = Path(buf.value).name
                    finally:
                        k32.CloseHandle(handle)
        except Exception:
            pass
        return info

    def _process_hook_health(self, event, now_mono=None):
        now_mono = time.monotonic() if now_mono is None else now_mono
        self.hook_health=(now_mono,dict(event))
        if self.input_focus:self.input_focus.reconcile_epoch(event.get('input_epoch'))
        dropped = int(event.get('dropped_total') or 0)
        cb_peak = int(event.get('callback_peak_us') or 0)
        next_peak = int(event.get('next_hook_peak_us') or 0)
        hook_gap = int(event.get('hook_thread_gap_ms') or 0)
        ctrl_gap = int(event.get('control_thread_gap_ms') or 0)
        slow_cb = cb_peak > 50000
        slow_next = next_peak > 50000
        # H-7 Step 5: Dedicated TIME_CRITICAL hook thread gap > 50 ms is abnormal.
        hook_gap_limit = 50 if event.get('dedicated_hook_thread') else 500
        slow_thread = hook_gap > hook_gap_limit
        renew_bad = event.get('renew_ok') is False
        dropped_inc = dropped > self.hook_health_reported_drops
        abnormal = renew_bad or dropped_inc or slow_cb or slow_next or slow_thread
        if abnormal or now_mono - self.hook_health_logged_at >= 30.0:
            self.hook_health_logged_at = now_mono
            logging.info('Native hook health: %s', event)
        if renew_bad:
            self.hook_event_log.append('hook.renew_failed', renew_us=event.get('renew_us'), gap_ms=event.get('timer_gap_ms'))
        if slow_cb or slow_next or slow_thread:
            self.hook_event_log.append('hook.slow_callback',
                                       callback_peak_us=cb_peak,
                                       next_hook_peak_us=next_peak,
                                       hook_thread_gap_ms=hook_gap,
                                       hook_gap_in_next_ms=int(event.get('hook_gap_in_next_ms') or 0),
                                       hook_gap_other_ms=int(event.get('hook_gap_other_ms') or 0),
                                       control_thread_gap_ms=ctrl_gap)
        if dropped_inc:
            self.hook_event_log.append('hook.dropped', dropped_total=dropped, delta=dropped - self.hook_health_reported_drops)
        self.hook_health_reported_drops = dropped
        # H-11: External slow-hook warning when CallNextHookEx peak exceeds 200 ms
        # for 3 consecutive health intervals.
        if next_peak > 200000:
            self.slow_next_hook_streak += 1
            self.slow_next_hook_clear_streak = 0
            peak_ms = max(1, round(next_peak / 1000))
            prev_active = bool(self.slow_external_hook.get('active'))
            prev_peak = int(self.slow_external_hook.get('peak_ms') or 0)
            self.slow_next_hook_peak_ms = max(self.slow_next_hook_peak_ms, peak_ms)
            if self.slow_next_hook_streak >= 3:
                fg = self._foreground_summary()
                msg = f"其他软件的键盘钩子响应慢（最高 {self.slow_next_hook_peak_ms} ms），可能导致快捷键漏键"
                self.slow_external_hook = {
                    'active': True,
                    'peak_ms': self.slow_next_hook_peak_ms,
                    'streak': self.slow_next_hook_streak,
                    'foreground_pid': fg['pid'],
                    'foreground_class': fg['window_class'],
                    'foreground_process': fg['process'],
                    'message': msg,
                }
                if (not prev_active) or (self.slow_next_hook_peak_ms >= prev_peak + 50):
                    self.hook_event_log.append('hook.external_slow',
                                               peak_ms=self.slow_next_hook_peak_ms,
                                               streak=self.slow_next_hook_streak,
                                               foreground_pid=fg['pid'],
                                               foreground_class=fg['window_class'],
                                               foreground_process=fg['process'])
                    logging.warning('External slow keyboard hook detected (H-11): %s', self.slow_external_hook)
                if callable(self.on_tray_warning):
                    self.on_tray_warning(msg)
                if callable(self.status_changed):
                    self.status_changed()
        else:
            self.slow_next_hook_streak = 0
            if self.slow_external_hook.get('active'):
                self.slow_next_hook_clear_streak += 1
                if self.slow_next_hook_clear_streak >= 10:
                    self.slow_next_hook_clear_streak = 0
                    self.slow_next_hook_peak_ms = 0
                    self.slow_external_hook = {'active': False, 'peak_ms': 0, 'streak': 0, 'foreground_pid': None, 'foreground_class': '', 'foreground_process': '', 'message': ''}
                    if callable(self.on_tray_warning):
                        self.on_tray_warning('')
                    if callable(self.status_changed):
                        self.status_changed()

    def _launch_overlay(self):
        self._reap_parked_overlay()
        if self.stop.is_set() or self.overlay_closing is not None:
            return
        if self.process and self.process.poll() is None:
            return
        self.hwnd = None
        self.menu_ready.clear()
        self.shared_gradient_offer = False
        self.runtime.mkdir(parents=True, exist_ok=True)
        log_path=self.runtime/'overlay.log'
        if log_path.is_file() and log_path.stat().st_size>1024*1024:
            try:log_path.replace(log_path.with_suffix('.log.1'))
            except OSError:logging.warning('Could not rotate overlay.log', exc_info=True)
        with log_path.open("a", encoding="utf-8") as log:
            self.process = subprocess.Popen(overlay_command(self.url, self.token, self.runtime),
                                            cwd=str(ROOT), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                                            text=True, encoding='utf-8', bufsize=1,
                                            creationflags=0x08000000)
        self.menu_thread = threading.Thread(target=self._menu_events, args=(self.process,), name='imgui-menu', daemon=True)
        self.menu_thread.start()
        if not self.menu_ready.wait(5):
            raise RuntimeError('Dear ImGui 菜单未就绪，请查看 overlay.log')

    def _sync_menu_host(self):
        from .uxp_management import photoshop_process_ids
        from .process_integrity import photoshop_identity
        # A verified live process only keeps the overlay warm. Absence still
        # requires a complete process snapshot, including during restarts.
        known=self._menu_presence
        if known and photoshop_identity(known[0])==known:
            self._apply_menu_host_presence(True)
            return
        self._menu_presence=None
        try:
            pids=photoshop_process_ids()
            running=bool(pids)
            if running:self._menu_presence=photoshop_identity(pids[0])
        except OSError:
            running = None
        self._apply_menu_host_presence(running)

    def _overlay_idle(self):
        return (not (self.visible or self.hold_active or self.restore_pending or self.preview_input_guard)
                and not self.shared_map_ipc.busy(self.process) and self.overlay_can_idle())

    @staticmethod
    def _finish_retired_overlay(process, reader):
        # The old input pipe is closed. Drain only its own stream until exit.
        process.wait()
        reader.join()
        process.stdout.close()

    def _reap_parked_overlay(self):
        process = self.overlay_closing
        if process is not None and process.poll() is not None and not self.menu_thread.is_alive():
            with self.menu_lock:
                process.stdout.close()
                self.process = self.overlay_closing = None
                self.overlay_close_started = None
        elif (process is not None and self.overlay_close_started is not None and not self.hwnd
              and time.monotonic() - self.overlay_close_started >= 3 and self._overlay_idle()):
            # After confirmed window loss, an idle child may outlive the PS
            # process. Its late messages must not reach a replacement window.
            with self.menu_lock:
                if self.process is not process or not process.stdin.closed or self.hwnd:
                    return
                logging.warning('Detaching idle windowless MenuHost after EOF: %s',process.pid)
                reader = self.menu_thread
                self.process = self.overlay_closing = None
                self.overlay_close_started = None
                threading.Thread(target=self._finish_retired_overlay, args=(process, reader),
                                 daemon=True, name='retired-menu').start()

    @window_transition
    def _apply_menu_host_presence(self, running):
        if self.stop.is_set():
            return
        self._reap_parked_overlay()
        if running is None:
            # A failed process snapshot does not establish that Photoshop quit.
            if self.process is None and not self.photoshop_absent:
                self._launch_overlay()
            return
        changed = self.photoshop_absent == running
        self.photoshop_absent = not running
        if changed and self.status_changed:self.status_changed()
        if running:
            # An owned HWND can die with the previous PS instance while the
            # child still waits on stdin. Do not confuse this with startup:
            # require a previously attached window or an ended event stream.
            if not (self.process and self.process.poll() is None and not self.hwnd
                    and (self.menu_ready.is_set() or self.menu_thread and not self.menu_thread.is_alive())):
                self._launch_overlay()
                return
        with self.menu_lock:
            if (self.process and self.overlay_closing is None and self.process.poll() is None
                    and self._overlay_idle()):
                # MenuHost exits normally on EOF. An earlier window can finish
                # exiting before a fresh process publishes a new menu window.
                self.overlay_closing = self.process
                self.overlay_close_started = time.monotonic()
                if running:
                    logging.warning('MenuHost window disconnected, retiring idle process %s', self.process.pid)
                self.process.stdin.close()

    def _menu_events(self, process):
        shared_map = getattr(self, 'shared_map_ipc', None)
        try:
            for line in process.stdout:
                if process is not self.process or process is self.overlay_closing:
                    continue
                event = json.loads(line)
                if shared_map and shared_map.ingest(process, event):
                    continue
                if event.get('type') == 'menu.stall':
                    self.hook_event_log.append(
                        'menu.stall', total_ms=event.get('total_ms'), pump_ms=event.get('pump_ms'),
                        font_ms=event.get('font_ms'), draw_ms=event.get('draw_ms'),
                        present_ms=event.get('present_ms'), phase=event.get('phase', ''))
                    logging.warning('MenuHost UI stall: %s', event)
                    continue
                if event.get('type') == 'menu.first_frame':
                    ep = event.get('epoch')
                    frame_tick = int(event.get('tick_ms') or 0)
                    # Present can finish while _open still owns window_lock.
                    # Pair the original frame tick only after setup/show are
                    # published. Never hold the window lock during log I/O.
                    with self.window_lock:
                        if self.process is not process:
                            continue
                        rec = self._open_e2e_by_epoch.pop(ep, None)
                    if rec and frame_tick:
                        hook_tick = rec.get('hook_tick_ms') or 0
                        e2e_ms = (frame_tick - hook_tick) if (hook_tick and 0 <= frame_tick - hook_tick < 60000) else None
                        self.hook_event_log.append(
                            'menu.e2e', epoch=ep, hook_tick_ms=hook_tick, e2e_ms=e2e_ms,
                            setup_ms=rec.get('setup_ms'), show_ms=rec.get('show_ms'))
                    continue
                if event.get('type') == 'ready':
                    if self.process is not process:
                        continue
                    self.graphics=event.get('graphics',{})
                    self.shared_gradient_offer=event.get('shared_gradient_offer') is True
                    self.attach(event['hwnd'], event['pid'], self.token)
                    if shared_map and shared_map_trial():
                        host = SharedMapHost.from_ready(process, event)
                        if host is not None:
                            shared_map.attach(host)
                    for key in ('pie_right_inset','canvas_pie_right_inset'):
                        inset=event.get(key)
                        setattr(self,key,inset if type(inset) is int and 0<inset<310 else None)
                    self.menu_ready.set()
                    if self.status_changed:self.status_changed()
                elif event.get('type') == 'graphics':
                    self.graphics=event.get('graphics',{})
                    logging.info('Menu graphics: %s',self.graphics)
                elif event.get('type') == 'action':
                    if self.layer_tab_stage and event.get('session')==self.layer_tab_stage[1]:continue
                    log=logging.debug if event['action']=='mask.preview.update' else logging.info
                    log('Dear ImGui menu action: %s', event['action'])
                    self.notify({'action':event['action'], 'menu_epoch':event.get('session',self.menu_epoch),
                        **({'params':event['params']} if 'params' in event else {}),
                        **({'after_action':event['after_action']} if 'after_action' in event else {}),
                        **({'return_to_menu':event['return_to_menu']} if 'return_to_menu' in event else {})})
                elif event.get('type') == 'selection':
                    logging.info('Menu release decision: %s', event)
                elif event.get('type') == 'pattern.thumbnails':
                    if self.pattern_future:
                        self.pattern_future.cancel()
                    if not self.stop.is_set():
                        self.pattern_future = self.pattern_pool.submit(self._pattern_thumbnails, process, event, self.pattern_host_version)
        except Exception:
            logging.exception('Dear ImGui menu event stream failed')
        finally:
            if shared_map:
                shared_map.eof(process)
            if self.process is process:
                self.hwnd, self.visible = None, False
                self.shared_gradient_offer = False
                self.menu_ready.clear()

    def _pattern_thumbnails(self, process, event, version):
        from .pattern_thumbnails import thumbnails
        epoch, names = event.get('epoch'), event.get('names')
        if (self.process is not process or epoch != self.menu_epoch or not isinstance(names, list)
                or len(names) > 128 or any(not isinstance(n, str) or len(n) > 128 for n in names)):
            return
        tiles = thumbnails(version, names)
        if self.process is process and epoch == self.menu_epoch and version == self.pattern_host_version and not self.stop.is_set():
            self._send_menu_event({'type':'pattern.thumbnails', 'epoch':epoch, 'request':event.get('request'), 'tiles':tiles})

    def event(self, event):
        if event.get('type') not in ('status', 'operation', 'notice', 'popup.prepare', 'document', 'diagnostic.progress','mask.preview','preview.progress','preview.menu.confirmed','menu.tools.opened','menu.tools.result','menu.tools.preview.result','menu.tools.progress'):
            return
        preview=getattr(self,'mask_preview',None)
        if event.get('type') == 'status':
            self.pattern_host_version = event['data']['photoshop'].get('photoshop_version', '')
        if preview and event.get('type')=='preview.progress' and event.get('epoch')==preview.epoch:
            # A newly opened busy menu observes the same original transaction.
            event={**event,'epoch':self.menu_epoch}
        if preview and preview.epoch==self.menu_epoch and preview.phase=='preview' and not getattr(preview,'execution_exited',False):
            # Only the owning editor remains interactive. Other consumers still
            # receive the real busy/pending state and cannot submit operations.
            if event.get('type')=='status':
                event={**event,'data':{**event['data'],'photoshop':{**event['data']['photoshop'],
                    'busy':False,'uxp_recovery':{},'mask_preview':True}}}
            elif event.get('type')=='operation':event={**event,'busy':False}
        if preview and getattr(preview,'return_to_menu',False) and preview.phase=='commit' and not preview.closed:
            # Return only after the original receipt and guard release, never
            # on an intermediate bridge/status heartbeat.
            if event.get('type')=='operation':event={**event,'busy':True}
            elif event.get('type')=='status':event={**event,'data':{**event['data'],'photoshop':{**event['data']['photoshop'],'busy':True}}}
        if event.get('type')=='preview.progress':
            self.preview_pending_feedback()
        elif event.get('type')=='mask.preview' and not event.get('active'):
            self.preview_pending_feedback()
        self._send_menu_event(event)

    def preview_pending_feedback(self):
        """A separate click-through indicator, never a reopened menu or PS query."""
        with self.window_lock:
            preview=getattr(self,'mask_preview',None)
            guard=self.preview_input_guard
            active=bool((guard or preview and not preview.closed and not getattr(preview,'execution_exited',False) and preview.phase in ('commit','cancel'))
                        and not self.visible and (guard or self.settings['enabled'])
                        and self.target and getattr(self,'preview_hint_anchor',None))
            value={'type':'preview.pending','active':active}
            if active:
                progress=preview.progress(read=False) if preview else None
                if guard and (guard.get('unknown') or guard.get('release')):
                    progress={'stage':'unknown' if guard.get('unknown') else 'release','phase':'cancel','operation':'预览收尾','done':0,'total':0,'frame':0}
                if progress:
                    value.update({key:progress[key] for key in ('stage','phase','operation','done','total','frame')})
                    value.update(epoch=guard['epoch'] if guard else preview.epoch,owner=guard['owner'] if guard else self.target,anchor=self.preview_hint_anchor)
                else:
                    active=False;value['active']=False
            now=time.monotonic()
            if value==self.preview_hint_value and (not active or now-self.preview_hint_at<.5):return
            keys=('active','epoch','phase','stage')
            if tuple(value.get(k) for k in keys)!=tuple(self.preview_hint_value.get(k) for k in keys):
                logging.info('Preview finishing feedback: %s', {k:value[k] for k in
                    ('active','epoch','phase','stage','owner','anchor') if k in value})
            self.preview_hint_value=dict(value);self.preview_hint_at=now
            self.preview_hint_serial+=1;value['serial']=self.preview_hint_serial
        self._send_menu_event(value)

    @window_transition
    def clipboard_workspace(self):
        self.require_action_focus()
        # The verified scope also permits the Caps popup while it briefly
        # remains foreground during the handoff back to Photoshop.
        return self.target

    def layer_move_choice_window(self, hwnd, owner):
        import win32con,win32process
        try:
            popup=win32process.GetWindowThreadProcessId(hwnd)
            style=self.gui.GetWindowLong(hwnd,win32con.GWL_EXSTYLE)
            return (self.layer_move_active and self.process is not None and popup[1]==self.process.pid and
                    popup==win32process.GetWindowThreadProcessId(self.hwnd) and
                    self.gui.GetWindow(hwnd,win32con.GW_OWNER)==owner and
                    self.gui.GetClassName(hwnd)=='PhotoshopMenuLayerMove' and
                    bool(style&win32con.WS_EX_NOACTIVATE) and not style&win32con.WS_EX_TRANSPARENT)
        except Exception:
            return False

    def layer_move_click_workspace(self, owner, menu_epoch, ticket=None, *, choice=None):
        focus=self.input_focus
        def sample():
            self.require_action_focus()
            if (not focus or self.visible or self.menu_epoch!=menu_epoch or self.target!=owner or
                    self._workspace_root(self.gui.GetForegroundWindow())!=owner):
                raise RuntimeError('图层移动菜单或 Photoshop 前台已改变')
            generation=(focus.native_epoch,focus.snapshot()[0])
            native=focus.native_sample()
            observed=focus.shortcut_context()
            hwnd=native.get('focus')
            if (not native.get('workspace') or native.get('blocked') or native.get('root')!=owner or not hwnd or
                    native.get('state')=='input' or observed.get('state') not in ('non-input','unknown') or
                    observed.get('epoch')!=generation[0] or observed.get('root') not in (0,owner) or
                    observed.get('focus') not in (0,hwnd) or generation!=(focus.native_epoch,focus.snapshot()[0])):
                raise RuntimeError('输入焦点已改变或被占用，未移动图层')
            identity={'root':owner,'focus':hwnd,'epoch':generation[0]}
            return identity,(self.hwnd,generation,native.get('identity'),native.get('layout')),observed,native

        with self.window_lock:
            identity,scope,observed,native=sample()
            current=(identity,scope)
            if ticket is not None:
                if current!=ticket[:2]:raise RuntimeError('图层移动确认后的输入焦点已改变')
                if len(ticket)==3 and (focus.layer_move_ime_stamp(native)!=ticket[2] or sample()[:2]!=current):
                    raise RuntimeError('图层移动确认后的输入法状态已改变')
                self.require_layer_frame(identity,reserved=True)
                return ticket
            if observed['state']=='non-input':
                self.require_layer_frame(identity,accepted=observed)
                return current
            if (isinstance(choice,dict) and all(type(choice.get(k)) is int and choice[k]>0 for k in
                    ('hwnd','pressed','released')) and self.layer_move_choice_window(choice['hwnd'],owner)):
                native_focus=focus.layer_move_native_focus(native,scope[1],choice) if 'native' in choice else None
                if native_focus is not None:
                    accepted,stamp=native_focus
                    if (accepted=={'state':'non-input',**identity} and focus.layer_move_ime_stamp(native)==stamp and
                            sample()[:2]==current):
                        self.require_layer_frame(identity,accepted=accepted)
                        return (*current,stamp)
                    raise RuntimeError('图层移动点击后的输入上下文已改变')
                masked=focus.layer_move_mouse_focus(native,scope[1],choice['hwnd'],choice['pressed'],choice['released'])
                if masked=={'state':'non-input',**identity} and sample()[:2]==current:
                    self.require_layer_frame(identity,accepted=masked)
                    return current

        # The writer's operation lock suppresses UIA and tool observation.
        # Only request the independent read before reserving that lock.
        # Leave time for both the fresh Photoshop tool read and UIA on a busy host.
        timeout=.8
        deadline=time.monotonic()+timeout
        verified=focus.verify_mark_focus(owner,identity['focus'],identity['epoch'],timeout=timeout)
        with self.window_lock:
            latest,latest_scope,_,_=sample()
            if time.monotonic()>=deadline:raise RuntimeError('输入状态核对已过期，未移动图层')
            if (latest,latest_scope)!=current or verified!={'state':'non-input',**identity}:
                raise RuntimeError('输入状态未确认，未移动图层')
            self.require_layer_frame(identity,accepted=verified)
            return current

    def layer_move_mark_workspace(self, expected=None):
        import win32api
        with self.window_lock:
            owner=self.clipboard_workspace()
            popup,epoch=self.hwnd,self.menu_epoch
            scope=(owner,popup,epoch)
            if (not popup or not self.input_focus or self.menu_tools_active or (self.visible and self.color_editor_active) or
                    (expected and (scope!=expected[:3] or self.visible))):
                raise RuntimeError('剪切移动的菜单或输入目标已改变')
            input_epoch=self.input_focus.native_epoch
            origin=self.input_focus.shortcut_context()
            origin_focus=expected[3] if expected else origin.get('focus') if origin.get('root')==owner else None
            if origin.get('state')=='input' or not origin_focus or (expected and expected[4]!=input_epoch):
                raise RuntimeError('未确认标记开始时的焦点')
            if self.visible:self.hide(restore=False)
            foreground=self.gui.GetForegroundWindow()
            saw_popup=foreground==popup
            renewed=False
            if not expected and foreground==popup and self.restore_pending:
                if not 0<epoch<0x80000000 or self.gui.GetWindow(popup,4)!=owner:
                    raise RuntimeError('剪切移动的菜单所有者已改变')
                packet=(epoch<<32)|((win32api.GetTickCount()+500)&0xffffffff)
                self.gui.PostMessage(popup,0x8029,owner,packet)
            if not expected:self.input_focus.refresh()
        deadline=time.monotonic()+.75
        while True:
            with self.window_lock:
                foreground=self.gui.GetForegroundWindow()
                if time.monotonic()>=deadline:
                    raise RuntimeError('图层移动的焦点等待已过期')
                saw_popup=saw_popup or foreground==popup
                current_epoch=self.input_focus.native_epoch
                if current_epoch!=input_epoch:
                    # Windows changed the input generation when our exact hidden popup
                    # returned to its owner. Re-observe the new generation from scratch.
                    if (expected or renewed or not saw_popup or current_epoch!=input_epoch+1 or
                            getattr(self,'cut_menu_return',None)!=(popup,owner,current_epoch) or foreground!=owner or
                            self.gui.IsWindowVisible(popup) or self.gui.GetWindow(popup,4)!=owner):
                        raise RuntimeError('图层移动的焦点已改变')
                    input_epoch=current_epoch
                    renewed=True
                if (self.visible or (self.target,self.hwnd,self.menu_epoch)!=scope or
                        (self._workspace_root(foreground)!=owner and
                         (expected or foreground!=popup or not self.restore_pending))):
                    raise RuntimeError('前台窗口或菜单会话已改变，未标记图层')
                if self._workspace_root(foreground)==owner:
                    observed=self.input_focus.shortcut_context()
                    if observed.get('state')=='input':
                        raise RuntimeError('正在编辑输入框，未标记图层')
                    if observed.get('root')==owner and observed.get('focus') and observed['focus']!=origin_focus:
                        raise RuntimeError('标记期间输入焦点已改变')
                    if observed.get('epoch')==input_epoch:
                        if observed.get('root') not in (None,0,owner):
                            raise RuntimeError('标记期间输入焦点已改变')
                        # The foreground can already be Photoshop while its attached input
                        # queue still reports our own hidden menu as the keyboard focus.
                        sample=self.input_focus.native_sample()
                        if sample.get('state')=='input' or sample.get('blocked'):
                            raise RuntimeError('正在编辑或焦点被占用，未标记图层')
                        if sample.get('focus') and sample['focus']!=origin_focus:
                            raise RuntimeError('标记期间输入焦点已改变')
                        foreign_focus=sample.get('foreign_focus')
                        if foreign_focus:
                            if expected or foreign_focus!=popup or self.gui.GetWindow(popup,4)!=owner:
                                raise RuntimeError('焦点已离开图层移动菜单')
                        elif sample.get('workspace') and sample.get('root')==owner and sample.get('focus')==origin_focus:
                            if renewed or observed.get('state')!='non-input' or observed.get('focus')!=origin_focus:
                                break
                            self.require_layer_frame(accepted=observed)
                            ticket=(*scope,observed['focus'],observed['epoch'])
                            if expected and expected!=ticket:raise RuntimeError('标记期间输入焦点已改变')
                            return ticket
            if expected or time.monotonic()>=deadline:
                raise RuntimeError('未确认 Photoshop 非输入焦点，未标记图层')
            time.sleep(.012)
        # An inspect can clear the shared classification while Photoshop returns to the
        # exact same HWND. Obtain independent host + UIA evidence outside the window lock.
        verified=self.input_focus.verify_mark_focus(owner,origin_focus,input_epoch)
        with self.window_lock:
            if (verified!={'state':'non-input','root':owner,'focus':origin_focus,'epoch':input_epoch} or
                    self.visible or (self.target,self.hwnd,self.menu_epoch)!=scope or
                    self._workspace_root(self.gui.GetForegroundWindow())!=owner or
                    self.input_focus.native_epoch!=input_epoch or self.input_focus.shortcut_context().get('state')=='input'):
                raise RuntimeError('未独立确认 Photoshop 非输入焦点，未标记图层')
            self.require_layer_frame(accepted=verified)
            return (*scope,origin_focus,input_epoch)

    @window_transition
    @per_monitor_dpi
    def clipboard_chooser(self, owner, epoch):
        if self.clipboard_workspace()!=owner or epoch is not None and epoch!=self.menu_epoch:
            raise RuntimeError('剪贴板目标已改变')
        if not self.visible:
            self._open(hold=True,origin=self._clipboard_anchor(owner),keyboard_anchor=True,clipboard_only=True,activate=False)
        self.hold_active=False
        self._activate_held_menu()
        self.clipboard_epoch=self.menu_epoch
        self.menu_context_pending=None
        self.layer_wake.set()
        return self.menu_epoch

    @per_monitor_dpi
    def _clipboard_anchor(self, owner):
        import win32api
        x,y=win32api.GetCursorPos()
        left,top,right,bottom=self.gui.GetWindowRect(owner)
        if left<=x<right and top<=y<bottom:return x,y
        return (left+right)//2,(top+bottom)//2

    def note_clipboard_command(self, command):
        modes = {
            'shape.copyFill': '填充', 'shape.pasteFill': '填充',
            'copyStyle': '样式', 'pasteStyle': '样式', 'text.format': '文字样式',
            'shape.copyFillStyle': '填充+样式', 'shape.pasteFillStyle': '填充+样式',
            'shape.copyPaint': '外观', 'shape.pastePaint': '外观',
            'shape.copyStroke': '描边', 'shape.pasteStroke': '描边',
            'shape.copyStrokeColor': '描边色', 'shape.pasteStrokeColor': '描边色',
        }
        mode = modes.get(command)
        if not mode:
            return
        self.clipboard_mode = mode
        if self.caps_tip_visible:
            self.update_shortcut_tip(True)

    def _shortcut_tip_items(self):
        shortcuts = self.settings.get('shortcuts') or {}
        prefix = self.settings.get('shortcut_prefix','capslock')
        def caps_key(name):
            raw = str(shortcuts.get(name, '')).strip().lower()
            if not raw:
                return ''
            parts = raw.split('+')
            if prefix not in parts[:-1]:
                return ''
            others = [p.upper() for p in parts if p != prefix]
            return '+'.join(others)
        items = []
        d_key = caps_key('copyShapeFill')
        c_key = caps_key('copyStyle')
        v_key = caps_key('pasteStyle')
        x_key = caps_key('cutMove')
        f_key = caps_key('editStyle')
        g_key = caps_key('collapseGroups')
        w_key = caps_key('selectAbove')
        s_key = caps_key('selectBelow')
        if d_key: items.append(f'{d_key} 填充/文字样式')
        if c_key: items.append(f'{c_key} 图层样式')
        if d_key and c_key: items.append(f'{d_key}+{c_key} 一起复制')
        if v_key:
            suffix = f'[{self.clipboard_mode}]' if self.clipboard_mode else ''
            items.append(f'{v_key} 粘贴{suffix}')
        if x_key: items.append(f'{x_key} 移动')
        if f_key: items.append(f'{f_key} 样式窗')
        if g_key: items.append(f'{g_key} 折叠/展开组')
        if w_key and s_key: items.append(f'{w_key}/{s_key} 选层')
        return items

    def _shortcut_tip_text(self):
        items = self._shortcut_tip_items()
        return ' | '.join(items) if items else ''

    def update_shortcut_tip(self, visible):
        enabled = bool(self.settings.get('shortcut_corner_tip', True))
        show = bool(visible and enabled and not self.visible)
        self.caps_tip_visible = show
        if not self.hwnd:
            return
        owner = 0
        if show:
            try:
                fg = self.gui.GetForegroundWindow()
                root = self._workspace_root(fg) if fg else 0
                if root and self._is_photoshop(root):
                    owner = root
            except Exception:
                owner = 0
            if not owner:
                self.caps_tip_visible = False
                show = False
        items = self._shortcut_tip_items() if show else []
        self._send_menu_event({
            'type': 'shortcut.tip',
            'visible': show,
            'owner': owner,
            'items': items,
            'text': ' | '.join(items) if items else '',
        })

    @window_transition
    def clipboard_feedback(self, owner, message):
        if not self.hwnd or not owner or not self._is_photoshop(owner):return
        self.preview_hint_serial+=1
        self._send_menu_event({'type':'preview.pending','active':True,'phase':'feedback',
            'message':str(message)[:160],'epoch':self.menu_epoch,'serial':self.preview_hint_serial,
            'owner':owner,'anchor':self._clipboard_anchor(owner)})

    def shared_map_available(self):
        process = self.process
        return (shared_map_trial() and process is not None and process is not self.overlay_closing and
                self.shared_map_ipc.supports(process) and process.poll() is None)

    def shared_map_unresolved(self):
        return self.shared_map_ipc.unresolved()

    @window_transition
    def _shared_map_open_host(self, owner, epoch, target):
        process = self.process
        if not self.shared_map_available():
            return None
        self.require_action_focus()
        context = self.menu_layer_context or {}
        panel = self.panel_context.current if self.panel_context else {}
        if (not self.visible or self.menu_epoch != epoch or self.target != owner or self.preview_input_guard or
                panel.get('kind') != 'layers' or self.gradient_window != (0, 0) or
                not self.gui.IsWindowVisible(self.hwnd) or self.gui.GetWindow(self.hwnd, 4) != owner or
                self._workspace_root(owner) != owner or gradient_map_menu_target(context) != target):
            raise SharedMapNotSent('The verified Gradient Map menu or target changed before dispatch')
        import win32process
        return process, win32process.GetWindowThreadProcessId(owner)[1]

    async def open_shared_gradient_map(self, owner, epoch, generation, draft, base, target):
        # The editor supplies its independently revalidated Photoshop draft.
        # Returning None is only capability unavailability, before dispatch.
        host = self._shared_map_open_host(owner, epoch, target)
        if host is None:
            return None
        process, owner_pid = host
        return await self.shared_map_ipc.open(
            process, owner, owner_pid, epoch, generation, copy.deepcopy(draft), copy.deepcopy(base),
            target=copy.deepcopy(target))

    def _send_shared_map_packet(self, process, event):
        if event['type'] == 'gradient.open':
            scope = event['shared_dock']
            with self.window_lock:
                try:
                    target = self._shared_map_open_host(scope['owner'], scope['epoch'], event['target'])
                except SharedMapNotSent:
                    raise
                except Exception as error:
                    raise SharedMapNotSent('The shared Gradient Map window is no longer available') from error
                if target is None or target[0] is not process or target[1] != scope['owner_pid']:
                    raise SharedMapNotSent('The shared Gradient Map host changed before dispatch')
                return self._send_menu_event({key:value for key,value in event.items() if key != 'target'},
                                             expected_process=process)
        return self._send_menu_event(event, expected_process=process)

    def _is_shared_map_peer(self, host, scope, generation, *, visible=False):
        import win32process
        hwnd, owner = scope['hwnd'], scope['owner']
        try:
            if (self.process is not host.process or self.hwnd != host.hwnd or not self.gui.IsWindow(hwnd) or
                    (visible and not self.gui.IsWindowVisible(hwnd)) or
                    self.gui.GetClassName(hwnd) != 'PhotoshopSharedGradientMapDock' or
                    self.gui.GetWindow(hwnd, 4) != owner or self._workspace_root(owner) != owner or
                    win32process.GetWindowThreadProcessId(hwnd)[1] != host.pid or
                    win32process.GetWindowThreadProcessId(owner)[1] != scope['owner_pid']):
                return False
            get_prop = ctypes.windll.user32.GetPropW
            get_prop.argtypes = (W.HWND, W.LPCWSTR)
            get_prop.restype = W.HANDLE
            return (get_prop(hwnd, 'PhotoshopMenu.SharedGradientMap.ReadyGeneration.v1') == generation and
                    get_prop(hwnd, 'PhotoshopMenu.GradientNavigation.Owner.v1') == owner)
        except Exception:
            return False

    def _send_menu_event(self, event, *, expected_process=None):
        with self.menu_lock:
            if expected_process is not None and self.process is not expected_process:
                return False
            if self.process and self.process is not self.overlay_closing and self.process.poll() is None:
                try:
                    if event.get('type')=='status':
                        data=event['data']
                        ps=data['photoshop']
                        fields=('connected','document','message','busy','queue_ready','queue_count','uxp_recovery',
                                'photoshop_version','uxp_version','uxp_ready','extended_label_colors','capabilities',
                                'ui_theme','ui_font_size','layer_preview_available','mask_preview','tool_patterns')
                        reduced={k:data[k] for k in ('version','settings','recent_documents','label_colors','gradient_clipboard') if k in data}
                        reduced['photoshop']={k:ps[k] for k in fields if k in ps}
                        event={'type':'status','data':reduced}
                    line=json.dumps(event,ensure_ascii=False,separators=(',',':'))
                    key=(self.process,line) if event.get('type')=='status' else None
                    if key is not None and key==self.last_menu_status:return
                    self.process.stdin.write(line + '\n')
                    self.process.stdin.flush()
                    if key is not None:
                        self.menu_document_host = (self.process if ps.get('connected') and
                                                   isinstance(ps.get('document'), str) else None)
                    if key is not None or event.get('type') in ('operation','document','notice'):
                        self.last_menu_status=key
                    return True
                except (OSError, ValueError):
                    self.last_menu_status=None
                    logging.exception('Dear ImGui menu update failed')
            return False

    def _menu_message(self, hwnd, message, wparam, lparam, *, tolerant=False):
        started = time.perf_counter()
        try:
            return self.gui.SendMessageTimeout(hwnd,message,wparam,lparam,2,500)[1]
        except Exception as exc:
            winerr = getattr(exc, 'winerror', None) or (exc.args[0] if exc.args and isinstance(exc.args[0], int) else None)
            if winerr == 1460:
                elapsed_ms = round((time.perf_counter() - started) * 1000, 1)
                self.hook_event_log.append('menu.unresponsive', message=hex(message), duration_ms=elapsed_ms)
                logging.warning('MenuHost SendMessageTimeout timed out: msg=%s duration_ms=%.1f', hex(message), elapsed_ms)
                if tolerant:
                    return 0
            raise

    def _menu_packet(self, tag, payload):
        buffer=ctypes.create_string_buffer(payload)
        packet=CopyData(tag,len(payload)+1,ctypes.cast(buffer,ctypes.c_void_p))
        return self._menu_message(self.hwnd,0x4a,0,ctypes.addressof(packet))

    def attach(self, hwnd, pid, token):
        import win32process
        if not self.process or self.process.poll() is not None or token != self.token or type(hwnd) is not int or type(pid) is not int:
            raise ValueError("无效的操作菜单连接")
        if pid != self.process.pid and process_parent(pid) != self.process.pid:
            raise ValueError("操作菜单进程不属于当前后台")
        if not self.gui.IsWindow(hwnd) or win32process.GetWindowThreadProcessId(hwnd)[1] != pid:
            raise ValueError("操作菜单窗口不匹配")
        self.hwnd = hwnd
        self.visible = False
        self.gui.ShowWindow(hwnd, 0)
        self.icons.apply(hwnd)
        self._native_config()

    def _workspace_root(self, hwnd):
        from .photoshop_windows import workspace_root
        return workspace_root(self.gui, hwnd)

    def _is_photoshop(self, hwnd):
        return bool(self._workspace_root(hwnd))

    @window_transition
    def _scope(self):
        inspection=getattr(self,"_stability_inspection",None)
        if inspection:
            try:inspection["check"]();return self._is_photoshop(inspection["root"])
            except RuntimeError:return False
        if not self.settings["enabled"]:
            return False
        hwnd = self.gui.GetForegroundWindow()
        root=self._workspace_root(hwnd)
        if root:
            if self.visible and self.text_tool_owner and root!=self.text_tool_owner:return False
            # Floating document windows can be hidden/replaced when PS changes
            # active documents. Keep popup ownership on the stable workspace.
            self.target = root
            self.caption_window = hwnd
            return True
        # Windows can retain our hidden popup as foreground while restoring
        # focus. It still belongs to this PS session, unlike a foreign app.
        owned = self._is_menu_window(hwnd)
        if not owned:
            self.restore_pending = False
        return bool((self.visible or self.restore_pending) and owned and self._is_photoshop(self.target))

    def _is_menu_window(self, hwnd):
        if not hwnd or not self.hwnd or not self.gui.IsWindow(hwnd):
            return False
        if hwnd == self.hwnd:
            return True
        import win32process
        try:
            owner = win32process.GetWindowThreadProcessId(self.hwnd)[1]
            return bool(owner and win32process.GetWindowThreadProcessId(hwnd)[1] == owner)
        except Exception:
            return False

    def focus_search_result(self, keep_menu=False):
        # A deliberate result click may activate PS; ordinary shortcuts keep
        # their existing foreground-only guard.
        roots=[]
        self.gui.EnumWindows(lambda hwnd,_:roots.append(hwnd) if self._is_photoshop(hwnd) and self._workspace_root(hwnd)==hwnd else None,None)
        if len(roots)!=1:raise RuntimeError('请仅保留一个可用的Photoshop工作区')
        root=roots[0]
        if not keep_menu:self.hide(restore=False)
        elif self._is_menu_window(self.gui.GetForegroundWindow()):
            import win32api
            with self.window_lock:
                window,epoch=self.hwnd,self.menu_epoch
                if not self.visible or not self.menu_tools_active or not 0<epoch<0x80000000:
                    raise RuntimeError('菜单会话已关闭，本次未执行')
                deadline=time.monotonic()+.5
                # Queue once; the native owner validates epoch and expiry before activation.
                packet=(epoch<<32)|((win32api.GetTickCount()+500)&0xffffffff)
                try:self.gui.PostMessage(window,0x8019,root,packet)
                except Exception as error:raise RuntimeError('菜单焦点交接未能提交，本次未执行') from error
            while True:
                foreground=self.gui.GetForegroundWindow()
                if self.hwnd!=window or self.menu_epoch!=epoch or not self.visible or not self.menu_tools_active:
                    raise RuntimeError('菜单会话已改变，本次未执行')
                if self._workspace_root(foreground)==root:break
                if not self._is_menu_window(foreground):raise RuntimeError('前台已改变，本次未执行')
                if time.monotonic()>=deadline:raise RuntimeError('菜单尚未将焦点交回PS，本次未执行；请先激活PS后重试')
                time.sleep(.01)
        if keep_menu and self._workspace_root(self.gui.GetForegroundWindow())!=root:
            raise RuntimeError('菜单未能将焦点交回PS或前台已改变，本次未执行')
        if self._workspace_root(self.gui.GetForegroundWindow())!=root:
            try:self.gui.SetForegroundWindow(root)
            except Exception:logging.info('Foreground activation not acknowledged; checking actual Photoshop focus',exc_info=True)
        if self._workspace_root(self.gui.GetForegroundWindow())!=root:
            # Cross-thread foreground activation is asynchronous; wait outside the menu lock.
            try:self.gui.SendMessageTimeout(root,0,0,0,2,200)
            except Exception as error:raise RuntimeError('Photoshop未及时响应，本次未执行') from error
        if self._workspace_root(self.gui.GetForegroundWindow())!=root:raise RuntimeError('Windows未允许激活Photoshop，本次未执行；请先激活PS后重试')
        self.require_action_focus()

    @window_transition
    def require_action_focus(self, allow_home=False):
        if not self._scope():
            raise RuntimeError("图层操作仅在 Photoshop 或由其唤出的操作菜单中可用")
        if self.panel_context:
            panel = self.panel_context.current if self.visible else self.panel_context.snapshot(self.target)
            if panel['kind'] == 'text' or panel.get('input_focused'):
                raise RuntimeError('正在编辑输入框，请先退出输入再执行图层操作')
            if panel['kind'] == 'home' and not allow_home:
                raise RuntimeError('当前为 Photoshop 首页，请进入文档后执行图层操作')

    def frame_input_context(self,identity,guard):
        with self.frame_grant_lock:grant=self.frame_grants.pop(identity,None)
        if grant and grant==guard:return {'state':'non-input',**grant}
        return self.input_focus.shortcut_context() if self.input_focus else None

    @window_transition
    def require_layer_frame(self, input_guard=None, reserved=False, accepted=None):
        self.require_action_focus()
        if reserved:
            sample=self.input_focus.native_sample() if self.input_focus else {}
            identity={key:sample.get(key) for key in ('root','focus')};identity['epoch']=getattr(self.input_focus,'native_epoch',None)
            if (not sample.get('workspace') or sample.get('blocked') or sample.get('state')=='input' or identity!=input_guard):
                raise RuntimeError('F触发后的原生焦点或输入世代已改变，本次未聚焦')
            return identity
        # Busy can clear the shared cache after dispatch reserved this press.
        observed=accepted if accepted is not None else self.input_focus.shortcut_context() if self.input_focus else {}
        if observed.get('state')!='non-input':raise RuntimeError('输入状态未确认，未聚焦图层')
        if input_guard is not None:
            if (not isinstance(input_guard,dict) or set(input_guard)!={'root','focus','epoch'} or
                    any(type(input_guard[k]) is not int or input_guard[k]<(0 if k=='epoch' else 1) for k in input_guard)):
                raise ValueError('无效的F聚焦输入身份')
            if any(observed.get(k)!=v for k,v in input_guard.items()):raise RuntimeError('F触发后的输入上下文已改变，本次未聚焦')
        identity={key:observed[key] for key in ('root','focus','epoch')}
        return self.require_layer_frame(identity,reserved=True) if accepted is not None else identity

    @window_transition
    def require_menu_tools(self, epoch):
        if not self.visible or epoch != self.menu_epoch or not self.menu_tools_active:
            raise RuntimeError('操作面板已关闭或重新打开，本次未执行')
        if self.dimension_open and not self.keep_typeset():
            raise RuntimeError('标注窗口或 Photoshop 会话已改变，请重新打开')
        self.require_action_focus()

    @per_monitor_dpi
    def open_menu_tools(self, mode, epoch=None,input_guard=None,selected_text=None):
        current=None
        try:
            with self.window_lock:
                if epoch is not None and (not self.visible or self.menu_epoch != epoch):
                    raise RuntimeError('菜单已关闭或重新打开')
                self.require_action_focus()
                if selected_text and selected_text.get('thumbnail_owner') and selected_text['thumbnail_owner']!=self.target:
                    raise RuntimeError('双击后活动 Photoshop 已改变')
                if input_guard is not None:
                    if (not isinstance(input_guard,dict) or set(input_guard)!={'root','focus','epoch'} or
                        any(type(input_guard[k]) is not int or input_guard[k]<(0 if k=='epoch' else 1) for k in input_guard)):
                        raise ValueError('无效的F输入保护身份')
                    observed=self.input_focus.shortcut_context() if self.input_focus else {}
                    if any(observed.get(k)!=value for k,value in input_guard.items()):
                        raise RuntimeError('F触发后的输入上下文已改变，本次未打开')
                if mode=='search' and self.input_focus and self.input_focus.shortcut_context()['state']!='non-input':
                    raise RuntimeError('输入状态尚未确认可使用F，请先退出文字编辑')
                if getattr(self,'mask_preview',None):raise RuntimeError('请先完成颜色或羽化调整')
                if not self.visible:self.open(hold=True,keyboard_anchor=True)
                current=self.menu_epoch
                if mode=='new-text':
                    if not self.panel_context or self.panel_context.current['kind']!='canvas':
                        raise RuntimeError('请在 Photoshop 画布上单选一个图层，然后按 Caps 打开新建文字')
                if mode=='table':
                    if not self.panel_context or self.panel_context.current['kind'] not in ('canvas','layers'):
                        raise RuntimeError('请在 Photoshop 画布或图层面板单选一个图层，然后按 Caps 打开表格')
                if mode=='dimension':
                    if not self.panel_context or self.panel_context.current['kind'] not in ('canvas','layers'):
                        raise RuntimeError('请在 Photoshop 画布或图层面板按 Caps 打开尺寸标注')
                if mode=='arrange' and (not self.panel_context or self.panel_context.current['kind'] not in ('canvas','layers')):
                    raise RuntimeError('请在 Photoshop 画布或图层面板按 Caps 打开混合与阵列')
                if mode in ('split','typeset'):
                    value=selected_text if selected_text is not None else self.menu_layer_context or {}
                    if selected_text is not None and (not fresh(value) or any(
                        value.get(key)!=self.layer_context.get(key) for key in ('session','document_id','layer_ids','kind','locked'))):
                        raise RuntimeError('文字选择已改变，请重新定位')
                    layer_count=len(value.get('layer_ids',[]))
                    multi_text=mode=='typeset' and value.get('kind')=='text' and 2<=layer_count<=64
                    if (value.get('kind') not in ('text','smart') or (layer_count!=1 and not multi_text) or value.get('locked')
                            or value.get('kind')=='smart' and value.get('text_source') is not True):
                        raise RuntimeError('请单选未锁定的文字图层或文字对象，或多选未锁定的文字图层后打开文本工具')
                    if selected_text is not None:self.menu_layer_context=dict(value)
                self.hold_active=False;self.menu_tools_active=True
                self.dimension_open=mode=='dimension'
                self.text_tool_owner=self.target if mode in ('split','typeset','table','new-text','dimension','arrange') else None
                self.text_tool_foreground=None
                self.typeset_open=mode in ('typeset','table','new-text','dimension','arrange')
                if self.input_focus:self.input_focus.menu_open('typeset' if mode in ('table','new-text','dimension','arrange') else mode)
                self.menu_epoch+=1
                current=self.menu_epoch
                self._dimension_binding=None
                if self.dimension_open:
                    if self.gui.GetWindow(self.hwnd,4)!=self.target:
                        raise RuntimeError('标注窗口所属的 Photoshop 已改变')
                    self._dimension_binding=self._dimension_identity()
                self._menu_message(self.hwnd,0x800d,1,self.menu_epoch)
                self._menu_message(self.hwnd,0x8010,1,0)
                import win32api
                anchor=win32api.GetCursorPos()
                rect=self.gui.GetWindowRect(self.target)
                work=win32api.GetMonitorInfo(win32api.MonitorFromWindow(self.target,2))['Work']
                dpi=self.icons.u.GetDpiForWindow(self.hwnd) or 96
                bounds=panel_bounds(rect,work,(round(anchor[0]+12*dpi/96),round(anchor[1]+12*dpi/96)),round((432 if mode=='search' else 632)*dpi/96),round((274 if mode=='search' else 780)*dpi/96))
                if mode in ('typeset','table','new-text','dimension','arrange'):
                    bounds=typeset_bounds(rect,work,dpi/96)
                self.gui.SetWindowPos(self.hwnd,0,*bounds,0x4|0x10)
                scale=dpi/96
                self.preview_hint_anchor=[round(bounds[0]+bounds[2]*.5),round(bounds[1]+bounds[3]*.5)]
                current=self.menu_epoch
            sequence=self._native_config()
            with self.native_applied:
                ready=bool(sequence) and self.native_applied.wait_for(lambda:self.native_applied_sequence>=sequence,.5)
            if not ready:
                raise RuntimeError('面板输入保护未就绪，本次未打开')
            self.require_menu_tools(current)
            return current
        except Exception:
            if current is not None:self.hide_if_epoch(current)
            raise

    @per_monitor_dpi
    @window_transition
    def resize_menu_tools(self,epoch,rows):
        self.require_menu_tools(epoch)
        import win32api
        current=self.gui.GetWindowRect(self.hwnd);rect=self.gui.GetWindowRect(self.target)
        work=win32api.GetMonitorInfo(win32api.MonitorFromWindow(self.target,2))['Work']
        scale=(self.icons.u.GetDpiForWindow(self.hwnd) or 96)/96
        bounds=panel_bounds(rect,work,current[:2],current[2]-current[0],round((274+30*max(0,min(8,rows)-1))*scale))
        self.gui.SetWindowPos(self.hwnd,0,*bounds,0x4|0x10)

    @window_transition
    def require_move_context(self, name):
        # Canvas and generic menus have no reordering operations.
        # Keep standalone PS chords unchanged; block stale menu/native-hook
        # dispatches too, rather than just hiding their buttons.
        if (name in ('moveToTop','moveToBottom','moveUp','moveDown','moveDocumentTop','moveDocumentBottom') and self.visible
                and self.panel_context and self.panel_context.current['kind'] in ('generic','canvas')):
            raise RuntimeError('通用操作不提供图层移动，请在图层面板重新打开菜单')

    @window_transition
    def outside_click(self, point):
        if not self.visible or not self.hwnd:
            return False
        if self.keep_typeset():return False
        rect = self.gui.GetWindowRect(self.hwnd)
        if rect[0] <= point[0] < rect[2] and rect[1] <= point[1] < rect[3]:
            return False
        if self.text_tool_owner and self._workspace_root(self.gui.WindowFromPoint(point))==self.text_tool_owner:
            return False
        scoped = self._scope()
        self.visible = False
        self.notify("dismiss")
        return scoped

    def _poll_priority_menu(self):
        # Give the first keyboard menu packet a short head start over discovery
        # of the background cache. Arm before reading so a result published
        # during the poll wakes this same monitor, even on the first attempt.
        pending=self.menu_context_pending
        priority=(pending and pending is self.menu_context_active and pending.get('hook_tick_ms')
                  and 'published_at' in pending and self.visible and pending['epoch']==self.menu_epoch
                  and getattr(self,'clipboard_epoch',None)!=self.menu_epoch
                  and not pending.get('applied_phase') and not pending.get('resume')
                  and not getattr(self,'layer_move_active',False) and not self.thumbnail_read and not self.thumbnail_target)
        if priority:
            until=min(pending['deadline'],pending['published_at']+.12)
            priority=time.monotonic()<until
        if priority:
            self.layer_wake.follow(pending['folder'],'menu-context-result.json')
        self._finish_menu_context()
        if (priority and self.menu_context_pending is pending and not pending.get('applied_phase')
                and self.visible and self.menu_epoch==pending['epoch'] and not self.stop.is_set()):
            remaining=until-time.monotonic()
            if remaining>0:
                self.layer_wake.wait(min(.04,remaining))
                return True
        return False

    def _monitor_layer_context(self):
        # Independent of UIA/focus inspection and the window lock. A slow panel
        # lookup must not leave the next menu with old selection eligibility.
        from .layer_context import unavailable
        last_tip=None
        try:
            while not self.stop.is_set():
                self.layer_wake.clear()
                delay=.04
                try:
                    # Priority path: when an open menu is waiting for its fresh read-only
                    # layer context, publish/finish that request BEFORE background cache reads.
                    self._cancel_closed_menu_context()
                    self._publish_menu_context()
                    if self._poll_priority_menu():continue
                    previous_context=self.layer_context
                    if self.visible or self._is_photoshop(self.gui.GetForegroundWindow()):
                        self.layer_context=self.layer_context_provider()
                    else:
                        self.layer_context=unavailable()
                        delay=2
                    wake=getattr(self,'layer_move_wake',None)
                    if wake and self.layer_context!=previous_context:wake()
                    self._observe_text_thumbnail()
                    isolation=self.layer_context.get('isolation_id')
                    owner=self._workspace_root(self.gui.GetForegroundWindow()) if isolation else 0
                    tip=(owner,isolation) if owner and not self.visible else (0,None)
                    if tip!=last_tip:
                        self._send_menu_event({'type':'isolation.tip','owner':tip[0],'id':tip[1] or ''})
                        last_tip=tip
                    self._cancel_closed_menu_context()
                    self._publish_menu_context()
                    pending=self.menu_context_pending
                    folder=pending.get('folder') if pending and self.visible else None
                    if folder is None and getattr(self,'layer_move_active',False) and self.layer_context_watch_folder:
                        folder=self.layer_context_watch_folder()
                    idle_source=None
                    if (folder is None and delay<2 and not self.visible and not pending
                            and not self.thumbnail_read and not self.thumbnail_target
                            and not getattr(self,'layer_move_active',False) and self.layer_context_watch_folder):
                        folder=self.layer_context_watch_folder()
                        if folder is not None:
                            # Local menu/focus wakes bypass this filter. Only the
                            # idle reader can ignore unrelated receipt writes.
                            idle_source='layer-context.json'
                            delay=.2
                    if idle_source:self.layer_wake.follow(folder,idle_source)
                    else:self.layer_wake.follow(folder)
                    self._finish_menu_context()
                except Exception:
                    self.layer_context=unavailable()
                    logging.exception('Layer cache monitor failed')
                self.layer_wake.wait(delay)
        finally:
            self.layer_wake.follow(None)

    @staticmethod
    def _windows_tick():
        tick=ctypes.WinDLL('kernel32',use_last_error=True).GetTickCount64
        tick.restype=ctypes.c_ulonglong
        return tick()

    _thumbnail_tick = _windows_tick

    def _observe_text_thumbnail(self):
        previous=self.thumbnail_target
        try:
            target=self._text_thumbnail_candidate(previous)
        except Exception:
            logging.debug('Native text thumbnail observation unavailable',exc_info=True)
            target=None
        if target is None and self.thumbnail_read:
            request=self.thumbnail_read
            self.thumbnail_read=None
            try:self.menu_context_canceller(request)
            except (OSError,ValueError,RuntimeError):pass
        self.thumbnail_target=target
        if (previous and previous['config'])!=(target and target['config']):self._native_config()

    @per_monitor_dpi
    def _text_thumbnail_candidate(self,previous):
        if (not self.thumbnail_allowed or not self.thumbnail_allowed() or self.visible or
                self.preview_input_guard or not self.panel_context or not self.menu_context_requester or self.menu_context_active):
            return None
        import win32api
        owner=self._workspace_root(self.gui.GetForegroundWindow())
        if not owner:return None
        hovered=self.gui.WindowFromPoint(win32api.GetCursorPos())
        now=time.monotonic()
        panel=0
        cached=self.thumbnail_window
        if hovered and hovered!=owner and self.gui.GetClassName(hovered)=='PSViewC':
            if cached and cached[:2]==(owner,hovered) and cached[3]>=now:panel=cached[2]
            else:
                panel=self.panel_context.layer_list_window(hovered,owner)
                self.thumbnail_window=(owner,hovered,panel,now+.5)
        panel=panel if panel==hovered else 0
        current=dict(self.layer_context)
        if (not fresh(current) or current.get('kind')!='smart' or current.get('locked') or len(current.get('layer_ids',[]))!=1):
            return {'config':[owner,panel,0,0]} if panel else None
        selection=(current['session'],current['document_id'],current['layer_ids'][0])
        # Pre-arm the actual Layers list for an already selected object. Waiting
        # for hover can lose the first physical down of a fast double-click.
        if not panel:
            cached=self.thumbnail_docked_window
            if not cached or cached[0]!=owner or now>=cached[2]:
                cached=(owner,self.panel_context.docked_layer_list_window(owner),now+1)
                self.thumbnail_docked_window=cached
            panel=cached[1]
        observed=self.thumbnail_source
        renew=bool(observed and observed[0]==selection and observed[1])
        stamp=self._text_thumbnail_source_stamp(selection,now,refresh=bool(panel==hovered) or renew)
        if not panel:return {'config':[0,0,0,0]}
        age=wall_time_ms(time.time)-stamp
        if not 0<=age<=1500:return {'config':[owner,panel,0,0]}
        config=previous['config'] if previous else []
        if previous and config[:2]==[owner,panel] and previous.get('selection')==selection:
            identity=config[2]
            expires=config[3] if previous.get('stamp')==stamp else None
        else:
            self.thumbnail_generation+=1
            identity=self.thumbnail_generation
            expires=None
            logging.info('Native text thumbnail armed: identity=%s document=%s layer=%s',identity,selection[1],selection[2])
        if expires is None:expires=self._thumbnail_tick()+max(0,int(1500-age))
        return {'config':[owner,panel,identity,expires],'selection':selection,'stamp':stamp}

    def _text_thumbnail_source_stamp(self,selection,now,*,refresh):
        """Use the existing read-only UXP menu mailbox while no menu owns it."""
        request=self.thumbnail_read
        if request and request['selection']!=selection:
            self.menu_context_canceller(request)
            self.thumbnail_read=request=None
            self.thumbnail_next_read=0
        if request:
            try:
                from .layer_context import validate
                path=request['folder']/'menu-context-result.json'
                if path.stat().st_size>8*1024*1024:raise ValueError('Text source exceeds read limit')
                snapshot=json.loads(path.read_text('utf-8-sig'))
                if snapshot.get('menu_request_id')==request['id'] and snapshot.get('menu_phase')=='completed':
                    self.thumbnail_read=None
                    context=validate(snapshot,request['session'])
                    matches=(context.get('session'),context.get('document_id'),context.get('layer_ids'))==(
                        selection[0],selection[1],[selection[2]])
                    stamp=context['plugin_time_ms'] if matches and context.get('text_source') is True else 0
                    self.thumbnail_source=(selection,stamp)
                    self.thumbnail_next_read=now+(0.8 if stamp else 2)
            except (OSError,ValueError,AttributeError,TypeError):pass
            if self.thumbnail_read and now>request['deadline']:
                self.menu_context_canceller(request)
                self.thumbnail_read=None
                self.thumbnail_next_read=now+2
        elif not self.thumbnail_source or self.thumbnail_source[0]!=selection or refresh and now>=self.thumbnail_next_read:
            self.thumbnail_next_read=now+.8
            if not self.thumbnail_source or self.thumbnail_source[0]!=selection:self.thumbnail_source=(selection,0)
            request=self.menu_context_requester(0)
            if request:self.thumbnail_read={**request,'selection':selection}
        observed=self.thumbnail_source
        return observed[1] if observed and observed[0]==selection else 0

    @window_transition
    def require_text_thumbnail(self,event,*,accepted=None):
        now=self._thumbnail_tick()
        if (not self.thumbnail_allowed or not self.thumbnail_allowed() or self.visible or self.preview_input_guard or
                any(type(event.get(key)) is not int for key in ('root','hwnd','identity','tick')) or not event['identity'] or
                self._workspace_root(self.gui.GetForegroundWindow())!=event['root']):return None
        if accepted is None:
            candidate=self.thumbnail_target
            if (not candidate or candidate['config'][:3]!=[event['root'],event['hwnd'],event['identity']] or
                    not 0<=now-event['tick']<=400 or now>candidate['config'][3]):return None
            selection=candidate['selection']
        else:
            # The gesture already passed admission. The XMP read can take longer
            # than a click, and moving the pointer away is normal after release.
            if accepted['thumbnail_owner']!=event['root'] or event['identity']!=self.thumbnail_generation:return None
            selection=(accepted['session'],accepted['document_id'],accepted['layer_ids'][0])
        value=dict(self.layer_context)
        if (not fresh(value) or value.get('locked') or value.get('kind')!='smart' or
                len(value.get('layer_ids',[]))!=1 or (value.get('session'),value.get('document_id'),value['layer_ids'][0])!=selection):
            return None
        self.require_action_focus()
        return {**value,'text_source':True,'thumbnail_owner':event['root']}

    def _monitor(self):
        next_icon_refresh = 0
        next_host_check = 0
        was_photoshop_foreground = False
        delay=.1
        while not self.stop.is_set():
            self.window_wake.wait(delay)
            self.window_wake.clear()
            if self.stop.is_set():break
            delay=.1
            try:
                now = time.monotonic()
                if now >= next_host_check or (self.photoshop_absent and self.photoshop_foreground):
                    next_host_check = now + 2
                    self._sync_menu_host()
                panel_target=None
                if getattr(self,'native_style',None):
                    owner=self.target if (not self.visible and self.target and
                        self.gui.GetForegroundWindow()==self.target and self._is_photoshop(self.target)) else None
                    self.refresh_native_style(owner)
                with self.window_lock:
                    scoped = self._scope()
                    if self.layer_tab_stage and (not scoped or self.target!=self.layer_tab_stage[3]):
                        self._discard_layer_tab()
                    if self.edit_activation and not self.hold_active:
                        if scoped and self._await_edit_key():delay=.01
                        else:self.edit_activation=None
                    if scoped:
                        self._refresh_document_name()
                    ps_foreground = self._is_photoshop(self.gui.GetForegroundWindow())
                    if ps_foreground and not was_photoshop_foreground:
                        # Wake the layer-context monitor immediately when returning
                        # from another app instead of waiting up to 2 seconds.
                        self.layer_wake.set()
                    was_photoshop_foreground = ps_foreground
                    if not self.visible and self.panel_context and ps_foreground:
                        panel_target=self.target
                    if self.hwnd and not self.gui.IsWindow(self.hwnd):
                        logging.warning('Lost menu window %s for child %s',self.hwnd,getattr(self.process,'pid',None))
                        self.hwnd, self.visible = None, False
                        self.hold_active = self.restore_pending = False
                        self.menu_context_pending = None
                        next_host_check = 0
                    if self.hwnd and time.monotonic() >= next_icon_refresh:
                        self.icons.apply(self.hwnd)
                        next_icon_refresh = time.monotonic() + 2
                    if self.visible and not self.keep_typeset() and (not scoped or not self._is_photoshop(self.target)):
                        logging.info('Menu auto-hide: scoped=%s foreground=%s target=%s target_valid=%s',
                                     scoped, self.gui.GetForegroundWindow(), self.target, self._is_photoshop(self.target))
                        self.hide(restore=False)
                    if self.visible and self.text_tool_owner:
                        self._keep_text_tool_above_workspace()
                    self._native_config()
                if panel_target is not None:
                    self.panel_context.snapshot(panel_target,accept=lambda:
                        not self.visible and self.target==panel_target)
                    # Publish fresh input protection on this pass, rather
                    # than waiting an additional monitor interval.
                    self._native_config()
                self.maintain_preview_input_guard()
                self._close_completed_menu()
                if not scoped and not self.visible and not self.preview_input_guard:
                    delay=min(2, max(.1, next_host_check-time.monotonic()))
            except Exception:
                logging.exception("Window monitor failed")

    def _dimension_identity(self):
        import win32process
        identity=win32process.GetWindowThreadProcessId
        return (self.menu_epoch,self.hwnd,identity(self.hwnd),self.text_tool_owner,identity(self.text_tool_owner))

    @window_transition
    def keep_typeset(self):
        # This controls lifetime only. Host commands still require _scope().
        owner=self.text_tool_owner
        if not (self.visible and self.hwnd and self.typeset_open and self.settings['enabled'] and owner and
                self.gui.IsWindow(owner) and self.gui.GetClassName(owner)=='Photoshop'):
            return False
        actual=self.gui.GetWindow(self.hwnd,4)
        if not self.dimension_open:return actual==owner
        # The native dimension window removes GW_OWNER only after the verified
        # open. A foreign owner, recycled window or another epoch invalidates it.
        return bool(self.target==owner and (not actual or actual==owner) and
                    self._dimension_binding and self._dimension_binding==self._dimension_identity())

    @window_transition
    def _keep_text_tool_above_workspace(self):
        if self.dimension_open:
            if not self.keep_typeset():return
            # Independent windows no longer minimize automatically with PS.
            minimized=self.gui.IsIconic(self.text_tool_owner)
            if minimized!=self.gui.IsIconic(self.hwnd):
                self.gui.ShowWindow(self.hwnd,7 if minimized else 4)  # no activation
            if minimized:
                self.text_tool_foreground=None
                return
        foreground=self.gui.GetForegroundWindow()
        if self.dimension_open and foreground==self.text_tool_owner:
            # PS can reorder its windows after the foreground notification.
            # Only lift a covered editor. HWND_TOP alone may succeed while
            # leaving the detached editor behind the newly active workspace.
            x,y,r,b=self.gui.GetWindowRect(self.hwnd)
            covered=self.gui.WindowFromPoint(((x+r)//2,(y+b)//2))
            if (covered!=self.hwnd and self._workspace_root(covered)==foreground and
                    self.gui.GetForegroundWindow()==foreground and self.keep_typeset()):
                flags=0x1|0x2|0x10|0x200  # no move, resize, activation or owner reorder
                try:self.gui.SetWindowPos(self.hwnd,-1,0,0,0,0,flags)
                finally:self.gui.SetWindowPos(self.hwnd,-2,0,0,0,0,flags)
            self.text_tool_foreground=foreground
            return
        if foreground==self.text_tool_foreground:return
        self.text_tool_foreground=foreground
        if foreground!=self.text_tool_owner and self._workspace_root(foreground)==self.text_tool_owner:
            # The main owner already keeps its popup above it. An owned dock
            # can move ahead of its sibling when clicked.
            self.gui.SetWindowPos(self.hwnd,0,0,0,0,0,0x1|0x2|0x10|0x200)

    @window_transition
    def apply_settings(self, settings):
        self._discard_layer_tab()
        ime_changed=(self.settings.get('enabled',True)!=settings.get('enabled',True) or
            self.settings.get('ime_hook',True)!=settings.get('ime_hook',True))
        self.settings = settings
        if not settings["enabled"]:
            self.hide(restore=False)
        self._native_config()
        if ime_changed and self.input_language:self.input_language.activity()

    @per_monitor_dpi
    def open(self, context=False, hold=False, origin=None, keyboard_anchor=False, *, activate=True, trigger_tick=0):
        return self._open(context,hold,origin,keyboard_anchor=keyboard_anchor,activate=activate,trigger_tick=trigger_tick)

    def begin_stability_menu(self, pid, check, observe_busy=False):
        """Owned read-only inspection; production popup/context path, no input injection."""
        import win32process
        check()
        if self.visible or getattr(self,'_stability_inspection',None):raise RuntimeError('菜单已打开，测试未覆盖它')
        roots=[]
        self.gui.EnumWindows(lambda hwnd,_:roots.append(hwnd) if self.gui.IsWindowVisible(hwnd) and win32process.GetWindowThreadProcessId(hwnd)[1]==pid and self._workspace_root(hwnd)==hwnd else None,None)
        if len(roots)!=1:raise RuntimeError('无法唯一识别 Photoshop 工作区')
        root=roots[0];panel=self.panel_context
        current=panel.snapshot(root)
        if current.get('input_focused') or current.get('kind')=='text':raise RuntimeError('Photoshop 输入保护生效，测试停止')
        candidates=[]
        def visit(hwnd,_):
            if self.gui.IsWindowVisible(hwnd) and self.gui.GetClassName(hwnd)=='PSViewC':
                selected=panel.layer_list_window(hwnd,root)
                if selected and selected not in candidates:candidates.append(selected)
        self.gui.EnumChildWindows(root,visit,None)
        if len(candidates)!=1:raise RuntimeError('请显示唯一的图层面板后开始测试')
        bounds=self.gui.GetWindowRect(candidates[0]);cursor=((bounds[0]+bounds[2])//2,(bounds[1]+bounds[3])//2)
        inspection={'root':root,'cursor':cursor,'panel':{'kind':'layers','source':'verified-stability-list','hwnd':candidates[0],'input_focused':False},'check':check,'previous_panel':dict(panel.current)}
        with self.window_lock:
            inspection['frames_start']=self._menu_message(self.hwnd,0x800b,0,0)
            self._stability_inspection=inspection;panel.current=inspection['panel']
            # The dedicated busy-wake lab observes real operation events. The
            # normal stability runner keeps its existing read-only suppression.
            self._menu_message(self.hwnd,0x801a,2 if observe_busy else 1,0)
            try:
                self._open(hold=True,origin=cursor,_inspection=inspection)
                self._menu_message(self.hwnd,0x8010,1,0)
                return self.menu_epoch
            except Exception:
                self.end_stability_menu();raise

    @window_transition
    def stability_menu_state(self, epoch):
        if not getattr(self,'_stability_inspection',None) or epoch!=self.menu_epoch:raise RuntimeError('测试菜单轮次已变化')
        return {'epoch':epoch,'frames_start':self._stability_inspection['frames_start'],'visible':bool(self.visible and self.gui.IsWindowVisible(self.hwnd)),
            'delivery':dict(getattr(self,'menu_context_delivery',{})),
            'context':dict(self.menu_layer_context or {}),
            'native':self._menu_message(self.hwnd,0x801b,epoch,0),
            'frames':self._menu_message(self.hwnd,0x800b,0,0)}

    @window_transition
    def end_stability_menu(self):
        inspection=getattr(self,'_stability_inspection',None)
        if not inspection:return
        self.hide(restore=False)
        self._menu_message(self.hwnd,0x801a,0,0)
        self.panel_context.current=inspection['previous_panel'];self._stability_inspection=None

    def _refresh_document_name(self):
        from .document_caption import document_name
        from .photoshop_windows import workspace_root
        try:
            root = workspace_root(self.gui, self.target)
            if not root:
                return
            source = self.caption_window if (self.caption_window and
                workspace_root(self.gui, self.caption_window) == root and
                self.gui.GetClassName(self.caption_window) == 'OWL.DocumentWindow') else root
            name = document_name(self.gui.GetWindowText(source))
            if name and name != self.document_caption:
                self.document_caption = name
                self.event({'type':'document', 'name':name})
        except Exception:
            logging.debug('Document caption unavailable', exc_info=True)

    def _dismiss_layer_tooltip(self,root):
        # The PS layer-name tooltip can stay topmost while our no-activate
        # menu is displayed. Never dismiss another app's or a dialog's tip.
        try:
            import win32process
            gui=self.gui
            tip=gui.FindWindowEx(0,0,'PSToolTip',None)
            if (tip and gui.IsWindowVisible(tip) and gui.GetWindow(tip,4)==root and
                    gui.GetClassName(root)=='Photoshop' and gui.GetClassName(tip)=='PSToolTip' and
                    win32process.GetWindowThreadProcessId(tip)[1]==win32process.GetWindowThreadProcessId(root)[1]):
                ctypes.windll.user32.ShowWindowAsync(W.HWND(tip),0)
        except Exception:
            logging.debug('Photoshop layer tooltip unavailable',exc_info=True)

    @window_transition
    def _open(self, context=False, hold=False, origin=None, _inspection=None, keyboard_anchor=False, clipboard_only=False, *, activate=True, trigger_tick=0, stage_panel=0):
        self._discard_layer_tab()
        open_started = time.perf_counter()
        shape_not_before_ms = int(time.time()*1000) + 40 if hold else None
        import win32api
        import win32con as c
        hwnd = self.gui.GetForegroundWindow()
        foreground = hwnd
        if _inspection:hwnd=_inspection["root"]
        if self.restore_pending and self._is_menu_window(hwnd) and self._is_photoshop(self.target):
            hwnd = self.target
        if not self.settings["enabled"] or not self._is_photoshop(hwnd):
            self.hook_event_log.append('menu.show_blocked', reason='unscoped' if self.settings["enabled"] else 'disabled',
                                       foreground=hwnd, hold=hold)
            raise RuntimeError("请先让 Photoshop 主窗口获得焦点，再唤出操作菜单")
        from .photoshop_windows import workspace_root
        cursor = _inspection["cursor"] if _inspection else tuple(origin) if hold and origin is not None else win32api.GetCursorPos()
        root = workspace_root(self.gui, hwnd)
        rect = self.gui.GetWindowRect(root)
        host_rect = rect
        if not _inspection:self._dismiss_layer_tooltip(root)
        hovered = self.gui.WindowFromPoint(cursor)
        over_workspace = workspace_root(self.gui, hovered) == root
        if over_workspace:
            floating = self.gui.GetWindowRect(self.gui.GetAncestor(hovered, 2))
            rect = (min(rect[0], floating[0]), min(rect[1], floating[1]),
                    max(rect[2], floating[2]), max(rect[3], floating[3]))
        # The physical pointer may still be on the other display after a
        # keyboard focus switch. Never infer a layer or canvas from that point.
        # Expanded icon docks can have their own popup class inside the
        # workspace. Preserve their normal, live panel hit test.
        off_host_key = False
        if not (rect[0] <= cursor[0] < rect[2] and rect[1] <= cursor[1] < rect[3]):
            off_host_key = bool(hold and trigger_tick and not _inspection and not over_workspace)
            if not (keyboard_anchor or off_host_key):raise RuntimeError("鼠标需要位于 Photoshop 窗口内")
        # Floating docks may authorize the trigger, but their enclosing rectangle
        # can include another application. Place the popup in the main PS client.
        try:
            client = self.gui.GetClientRect(root)
            host_rect = (*self.gui.ClientToScreen(root, client[:2]), *self.gui.ClientToScreen(root, client[2:]))
        except (AttributeError, OSError):
            pass
        rect = host_rect
        self.target = root
        self.caption_window = hwnd
        if not clipboard_only:self._refresh_document_name()
        if not self.hwnd or not self.gui.IsWindow(self.hwnd):
            self.photoshop_absent = False
            self._launch_overlay()
            if not self.hwnd or not self.gui.IsWindow(self.hwnd):
                raise RuntimeError("操作菜单正在初始化，请稍后再试")
        u = ctypes.WinDLL("user32", use_last_error=True)
        u.GetDpiForWindow.argtypes, u.GetDpiForWindow.restype = [W.HWND], W.UINT
        monitor = (win32api.MonitorFromWindow(root,c.MONITOR_DEFAULTTONEAREST) if keyboard_anchor or not over_workspace
                   else win32api.MonitorFromPoint(cursor,c.MONITOR_DEFAULTTONEAREST))
        scale = (monitor_dpi(monitor) or u.GetDpiForWindow(hwnd) or 96) / 96
        work = win32api.GetMonitorInfo(monitor)["Work"]
        if min(rect[2], work[2]) <= max(rect[0], work[0]) or min(rect[3], work[3]) <= max(rect[1], work[1]):
            monitor = win32api.MonitorFromWindow(root, c.MONITOR_DEFAULTTONEAREST)
            work = win32api.GetMonitorInfo(monitor)["Work"]
            scale = (monitor_dpi(monitor) or u.GetDpiForWindow(root) or 96) / 96
        if off_host_key:
            cursor = keyboard_menu_anchor(cursor,rect,work)
        if stage_panel:
            panel=PanelContext.result('layers','pending-tab',stage_panel)
        elif _inspection:
            panel=_inspection['panel']
        else:
            panel=self.panel_context.snapshot(hwnd) if self.panel_context and not clipboard_only and not off_host_key else {'kind':'generic'}
        self.menu_layer_context=None
        if stage_panel:
            from .layer_context import unavailable
            self.menu_layer_context=unavailable()
        elif self.layer_context_provider and not clipboard_only and panel.get('kind')!='home':
            from .layer_context import fresh,unavailable
            self.menu_layer_context=dict(self.layer_context) if fresh(self.layer_context) else unavailable()
        self.menu_context_pending=None
        menu_read=hold and panel.get('kind')=='layers'
        cached=self.menu_layer_context or {}
        # The layer monitor can still be asleep after switching back to PS.
        # A canvas menu with no selection snapshot must not stay disabled.
        canvas_read=(hold and not clipboard_only and panel.get('kind')=='canvas'
                     and not panel.get('input_focused') and not cached.get('layer_ids'))
        text_only=(not menu_read and panel.get('kind') in ('generic','canvas','layers') and cached.get('kind')=='smart'
                   and not cached.get('locked') and len(cached.get('layer_ids',[]))==1)
        if not stage_panel and self.menu_context_requester and (menu_read or canvas_read or text_only):
            # Reserve an identity-protected refresh, but do not touch UXP files
            # before showing. Windows read-sharing retries run on the existing
            # layer monitor, outside the window/input lock.
            self.menu_context_pending={'epoch':self.menu_epoch+1,'unpublished':True,'deadline':time.monotonic()+10}
            if menu_read:
                self.menu_context_pending['shape_not_before_ms']=shape_not_before_ms
                if trigger_tick:self.menu_context_pending['hook_tick_ms']=trigger_tick
            if canvas_read:
                self.menu_context_pending['canvas_read']=True
            if text_only:
                self.menu_context_pending['text_target']={key:cached.get(key) for key in ('session','document_id','layer_ids')}
            self.layer_wake.set()
            self.menu_context_delivery={'phase':'queued','epoch':self.menu_epoch+1}
            from .layer_context import unavailable
            if menu_read:self.menu_layer_context=unavailable()
        from .shape_paint import metadata
        shape=metadata((self.menu_layer_context or {}).get('shape_editor'))
        self.color_editor_active=shape_editor_allowed(panel,shape,hold,self.menu_layer_context)
        if not self.color_editor_active:shape={'available':False}
        width = min(self.settings["menu_width"],260) if context else self.settings["menu_width"]
        height = min(self.settings["menu_height"],240) if context else self.settings["menu_height"]
        bounds = panel_bounds(rect, work, cursor, round(width*scale), round(height*scale))
        anchor, editor_right = bounds[2]//2, False
        if hold:
            home = panel.get('kind') == 'home'
            color_editor = self.color_editor_active or bool(stage_panel or menu_read and self.menu_context_pending)
            right_inset = (self.canvas_pie_right_inset or self.pie_right_inset
                           if panel.get('kind') == 'canvas' else self.pie_right_inset)
            bounds, anchor, editor_right = pie_layout(rect, work, cursor, scale, home=home, color_editor=color_editor,
                                                     right_inset=right_inset)
            if not home and rect[0] < bounds[0] == work[0] and cursor[0]-work[0] < (650 if color_editor else 310)*scale:
                left = adjacent_left_work(work, bounds, round(scale*96))
                if left:
                    bounds, anchor, editor_right = pie_layout(rect, work, cursor, scale, color_editor=color_editor, left_work=left,
                                                             right_inset=right_inset)
        # Recheck after setup: focus can change while a hotkey request is queued.
        if self.gui.GetForegroundWindow() != foreground or not self._is_photoshop(hwnd):
            raise RuntimeError("Photoshop 焦点已改变，已取消唤出")
        self.menu_tools_active = False
        self.dimension_open = False
        self._dimension_binding = None
        self.text_tool_owner = self.text_tool_foreground = None
        self.typeset_open = False
        context_ready = time.perf_counter()
        logging.info('Menu panel context: %s', panel)
        self.menu_epoch += 1
        self.edit_activation=None
        flags = panel_flags(panel, context, hold)
        if self.menu_layer_context is not None:
            from .layer_context import flags as layer_flags
            flags |= layer_flags(self.menu_layer_context)
        if hold:
            flags |= (min(65534,anchor)+1)<<40 | int(editor_right)<<56
            flags |= int(self.settings.get('gradient_direct_overlay', True))<<57
            if (self.settings.get('shortcuts') or {}).get('toggle') == 'capslock':
                flags |= 1<<61
        if clipboard_only:flags |= 1<<59
        envelope={'epoch':self.menu_epoch,'flags':flags}
        if not clipboard_only:
            if hold and origin is not None:envelope['origin']=origin
            envelope['shape']=shape
        payload=json.dumps(envelope,ensure_ascii=False,separators=(',',':')).encode('utf-8')
        if len(payload)+1>MAX_CONTEXT_PACKET_BYTES:
            # Oversize optional shape data must not prevent the menu opening.
            self.color_editor_active=False
            envelope['shape']={'available':False}
            payload=json.dumps(envelope,separators=(',',':')).encode('utf-8')
        try:
            accepted=self._menu_packet(0x4d4f504e,payload)
        except Exception:
            self.menu_context_pending=None
            raise
        if not accepted:
            self.menu_context_pending=None
            raise RuntimeError('操作菜单未接收本次窗口数据')
        self.preview_hint_anchor=[bounds[0]+anchor,
            round(bounds[1]+bounds[3]*.5)]
        activate=activate and not bool(_inspection)
        if stage_panel:
            # Render the actual radial once. No active popup, input, cached
            # capabilities or layer request until PS confirms this exact Tab.
            self.layer_tab_stage=(trigger_tick,self.menu_epoch,self.hwnd,root,stage_panel)
            self.gui.EnableWindow(self.hwnd,False)
            if self.gui.IsWindowEnabled(self.hwnd):raise RuntimeError('Tab preview still interactive')
        # A cross-thread owner joins PS's input queue. Attach only after the
        # edit has drained, otherwise even SWP_NOACTIVATE waits for PS.
        # Enter/Esc immediately followed by Tab is already owned by the
        # ordinary hold path. PS may still be finishing that preceding key.
        finishing=bool(not stage_panel and hold and not activate and trigger_tick and
                       panel.get('input_focused') and panel.get('kind')=='text' and
                       '+' not in self.settings.get('shortcuts',{}).get('toggle',''))
        if finishing:
            self.gui.EnableWindow(self.hwnd,False)
            try:
                show_popup(self.gui,self.hwnd,0,bounds,activate=False)
                self.gui.SetWindowLong(self.hwnd,c.GWL_HWNDPARENT,root)
                if self.gui.GetWindow(self.hwnd,4)!=root or self._workspace_root(self.gui.GetForegroundWindow())!=root:
                    raise RuntimeError('Photoshop 焦点已改变，已取消唤出')
            except Exception:
                self.gui.ShowWindow(self.hwnd,0)
                raise
            finally:self.gui.EnableWindow(self.hwnd,True)
        else:
            show_popup(self.gui,self.hwnd,0 if stage_panel else root,bounds,activate=activate)
        if not stage_panel:
            self.visible = True
            self.restore_pending = False
            if not clipboard_only:self.preview_pending_feedback()
            try:
                if activate:self.gui.SetForegroundWindow(self.hwnd)
            except Exception:
                pass
            self._native_config()
            if menu_read and not clipboard_only and not panel.get('input_focused'):
                self._warm_gradient_window(cached)
        logging.info('Menu shown: hwnd=%s foreground=%s target=%s', self.hwnd, self.gui.GetForegroundWindow(), hwnd)
        if hold:logging.info('Caps placement: cursor=%s centre=%s work=%s bounds=%s dpi=%s editor_right=%s',
                             cursor,self.preview_hint_anchor,work,bounds,round(scale*96),editor_right)
        setup_ms = round((context_ready-open_started)*1000, 1)
        show_ms = round((time.perf_counter()-context_ready)*1000, 1)
        self._open_e2e_by_epoch[self.menu_epoch] = {
            'hook_tick_ms': trigger_tick,
            'setup_ms': setup_ms,
            'show_ms': show_ms,
        }
        while len(self._open_e2e_by_epoch) > 8:
            self._open_e2e_by_epoch.pop(next(iter(self._open_e2e_by_epoch)))
        logging.info('Menu open timing: setup/context=%.1fms show=%.1fms total=%.1fms',
                     setup_ms, show_ms, (time.perf_counter()-open_started)*1000)
        return {"message": "操作菜单已打开", "panel_context": panel,'layer_context':self.menu_layer_context}

    @window_transition
    def _close_completed_menu(self):
        # Only native success + idle + the 450ms feedback interval qualify.
        # No Photoshop reads or window activation are needed to retire feedback.
        if not self.visible or not self.hwnd or getattr(self,'preview_input_guard',None):return
        if getattr(self,'clipboard_epoch',None)==self.menu_epoch:return
        preview=getattr(self,'mask_preview',None)
        if preview and not preview.closed:return
        if self._menu_message(self.hwnd,0x8018,0,0,tolerant=True)!=1:return
        return_mode=self._menu_message(self.hwnd,0x801c,0,0,tolerant=True)
        if return_mode in (1,2):
            if not self._scope():self.hide(restore=False);return
            panel=self.panel_context.current if self.panel_context else {}
            canvas_read=return_mode==1 and panel.get('kind')=='canvas'
            if (not canvas_read and panel.get('kind')!='layers') or panel.get('input_focused'):return
            attempt='busy_wake_attempt' if return_mode==1 else 'hover_return_attempt'
            if getattr(self,attempt,None)==self.menu_epoch:return
            if not self.menu_context_requester:return
            setattr(self,attempt,self.menu_epoch)
            self.menu_context_pending={'epoch':self.menu_epoch,'unpublished':True,
                'busy_wake':return_mode==1,'canvas_read':canvas_read,'hover_return':return_mode==2,'deadline':time.monotonic()+10}
            self.layer_wake.set()
            self.menu_context_delivery={'phase':'return-reading','epoch':self.menu_epoch}
            return
        self.hide(restore=self._scope())

    def _cancel_closed_menu_context(self):
        # Empty slots require no UI lock. A concurrent publisher sets
        # layer_wake; nonempty requests are always rechecked under the lock.
        if not getattr(self,'menu_context_active',None):return
        with self.window_lock:
            request=getattr(self,'menu_context_active',None)
            superseded=(isinstance(self.menu_context_pending,dict) and self.menu_context_pending is not request)
            failed_open=(self.menu_context_pending is None and self.menu_context_delivery.get('phase') in ('expired','error'))
            if not request or (self.visible and request['epoch']==self.menu_epoch and
                               getattr(self,'clipboard_epoch',None)!=self.menu_epoch and
                               not superseded and not failed_open):return
            closed=not self.visible or request['epoch']!=self.menu_epoch
        cancel=getattr(self,'menu_context_canceller',None)
        if cancel:cancel(request)
        with self.window_lock:
            if self.menu_context_active is not request:return
            self.menu_context_active=None
        # Do not infer delivery from the background selection or label a
        # same-menu retry as a close. Only report locally observed stages.
        if closed and request.get('hook_tick_ms') and request.get('read_stage')!='accepted':
            stage=request.get('read_stage') or ('reading' if request.get('acked') else 'published')
            self.hook_event_log.append('menu.closed_pending',epoch=request['epoch'],
                                       hook_tick_ms=request['hook_tick_ms'],read_stage=stage)

    def _emit_menu_context_state(self, epoch, phase, message='', retryable=False):
        if not self.visible or self.menu_epoch != epoch:
            return
        self._send_menu_event({
            'type': 'menu.context.state',
            'epoch': epoch,
            'phase': phase,
            'message': message,
            'retryable': bool(retryable),
        })

    def _schedule_menu_context_retry(self, pending, reason, message, delay_s=0.25):
        """Schedule at most ONE bounded read-only retry on the same open menu epoch."""
        attempt = int(pending.get('attempt', 0))
        if attempt >= 1 or not self.visible or self.menu_epoch != pending.get('epoch'):
            return False
        now = time.monotonic()
        retried = {
            'epoch': pending['epoch'],
            'unpublished': True,
            'attempt': attempt + 1,
            'not_before': now + delay_s,
            'deadline': now + 6.0,
        }
        if pending.get('hover_return'): retried['hover_return'] = True
        if pending.get('busy_wake'): retried['busy_wake'] = True
        if pending.get('canvas_read'): retried['canvas_read'] = True
        if 'text_target' in pending: retried['text_target'] = pending['text_target']
        if 'hook_tick_ms' in pending: retried['hook_tick_ms'] = pending['hook_tick_ms']
        self.menu_context_pending = retried
        self.menu_context_delivery = {
            'phase': 'retrying',
            'epoch': pending['epoch'],
            'attempt': retried['attempt'],
            'reason': reason,
        }
        self._emit_menu_context_state(pending['epoch'], 'retrying', message, retryable=False)
        self.layer_wake.set()
        return True

    @window_transition
    def retry_menu_context(self, epoch=None):
        """User-initiated read-only refresh for the currently open menu (never retries writes)."""
        if not self.visible or not self.menu_context_requester:
            return False
        if epoch is not None and epoch != self.menu_epoch:
            return False
        if self.menu_tools_active or getattr(self, 'clipboard_epoch', None) == self.menu_epoch:
            return False
        panel = self.panel_context.current if self.panel_context else {'kind': 'generic'}
        if panel.get('kind') not in ('layers', 'canvas') or panel.get('input_focused'):
            return False
        now = time.monotonic()
        pending = {
            'epoch': self.menu_epoch,
            'unpublished': True,
            'attempt': 1,
            'deadline': now + 8.0,
        }
        if panel.get('kind') == 'canvas':
            pending['canvas_read'] = True
        self.menu_context_pending = pending
        self.menu_context_delivery = {'phase': 'manual-retry', 'epoch': self.menu_epoch}
        self._emit_menu_context_state(self.menu_epoch, 'reading', '正在重新读取 Photoshop 图层状态…', retryable=False)
        self.layer_wake.set()
        return True

    def _warm_gradient_window(self, selection):
        # The cached selection is only a hint for starting a hidden renderer.
        # No descriptor, target, visibility or permission travels with it.
        warm=getattr(self,'gradient_window_warmup',None)
        if (warm and self.settings.get('gradient_direct_overlay') and
                (selection.get('kind')=='shape-fill' or selection.get('gradient_invitation')=='style') and
                len(selection.get('layer_ids',()))==1 and not selection.get('locked') and not selection.get('background')):
            warm(self.menu_epoch,self.target)

    def _publish_menu_context(self):
        if not self.menu_context_pending:return
        with self.window_lock:
            pending=self.menu_context_pending
            if pending and (pending.get('resume') or not self.visible or self.menu_epoch!=pending['epoch']
                    or time.monotonic()>pending['deadline']):
                return self._apply_menu_context(pending,None,None)
            if not pending or not pending.get('unpublished'):return
            if pending.get('not_before') and time.monotonic()<pending['not_before']:return
            if pending.get('resume'):self.menu_context_pending=None;return
            if not self.visible or self.menu_epoch!=pending['epoch'] or self.stop.is_set() or time.monotonic()>pending['deadline']:
                self.menu_context_pending=None;return
            pending['unpublished']=False  # Exactly one publication per attempt.
            options={'shape_not_before_ms':pending['shape_not_before_ms']} if 'shape_not_before_ms' in pending else {}
        pub_error=''
        try:
            request=self.menu_context_requester(pending['epoch'],**options)
            published_clock=time.perf_counter()
        except Exception as exc:
            logging.warning('Fresh menu context request failed (attempt=%s): %s', pending.get('attempt', 0), exc)
            pub_error=str(exc)
            request=None
        with self.window_lock:
            # Retain the published ID even if close/reopen raced publication.
            # The monitor cancels it outside this lock on its next iteration.
            if request:self.menu_context_active=request
            if self.menu_context_pending is not pending:return
            if request and self.visible and self.menu_epoch==pending['epoch'] and not self.stop.is_set():
                now=time.monotonic()
                request['deadline']=min(request['deadline'],pending['deadline'])
                request['attempt']=int(pending.get('attempt',0))
                request['published_at']=now
                if pending.get('hook_tick_ms'):
                    request['hook_tick_ms']=pending['hook_tick_ms']
                    request['published_clock']=published_clock
                # If UXP does not even acknowledge reading within 2.5s on attempt 0, trigger one bounded read-only retry.
                request['ack_deadline']=now+2.5 if request['attempt']==0 else request['deadline']
                if pending.get('hover_return'):request['hover_return']=True
                if pending.get('busy_wake'):request['busy_wake']=True
                if pending.get('canvas_read'):request['canvas_read']=True
                if 'text_target' in pending:request['text_target']=pending['text_target']
                self.menu_context_pending=request
            else:
                if self.visible and self.menu_epoch==pending['epoch'] and not self.stop.is_set():
                    if not self._schedule_menu_context_retry(pending,'publish-error','正在重新连接 Photoshop 图层状态…',0.25):
                        self.menu_context_delivery={'phase':'publish-failed','epoch':pending['epoch'],'error':pub_error}
                        self.menu_context_pending=None
                        self._emit_menu_context_state(pending['epoch'],'failed',
                            '无法读取图层状态（Photoshop 未响应或插件未就绪）',retryable=True)
                else:
                    self.menu_context_pending=None

    def _finish_menu_context(self):
        # Disk I/O and schema/catalog validation must not hold the same lock
        # used by Caps/open/hide. Revalidate the exact pending object on commit.
        if not self.menu_context_pending:
            self._menu_context_file_cache=None
            return
        with self.window_lock:
            pending=self.menu_context_pending
        if not pending:
            self._menu_context_file_cache=None
            return
        if 'id' not in pending:
            if not pending.get('unpublished'):
                return self._apply_menu_context(pending,None,None)
            return
        # The worker may wake after the acknowledgement threshold even though
        # PS already published. Inspect the file once before replacing the ID.
        if time.monotonic()>pending['deadline']:
            return self._apply_menu_context(pending,None,None)
        poll_started=None
        if pending.get('hook_tick_ms') and not pending.get('applied_phase'):
            try:poll_started=time.perf_counter_ns()
            except OSError:pass
        try:
            source=pending['folder']/'menu-context-result.json'
            def version(stat):
                return (stat.st_dev,stat.st_ino,stat.st_mtime_ns,stat.st_ctime_ns,stat.st_size)
            key=version(source.stat())
            observed_ns=None
            if poll_started is not None:
                try:observed_ns=wall_time_ns(time.time_ns)
                except OSError:pass
            cached=getattr(self,'_menu_context_file_cache',None)
            if cached and cached[0] is pending and cached[1]==key:
                snapshot=cached[2]
                if snapshot:
                    phase=snapshot.get('menu_phase')
                    # A repeated acknowledgement has no new data. Keep the
                    # deadline check above and never skip a rejected packet.
                    if (phase=='reading' and pending.get('acked') and not pending.get('resume')
                            and self.visible and pending['epoch']==self.menu_epoch):
                        return
                    if phase=='basic' and pending.get('applied_phase')=='basic':
                        return
                prepared=copy.deepcopy(cached[3]) if cached[3] is not None else None
                if prepared and version(source.stat())!=key:
                    self._menu_context_file_cache=None
                    return
            else:
                snapshot=json.loads(source.read_text('utf-8-sig'))
                prepared=None
                if (not isinstance(snapshot,dict) or snapshot.get('menu_request_id')!=pending['id']
                        or snapshot.get('session')!=pending['session'] or type(snapshot.get('schema')) is not int
                        or snapshot['schema']!=1):
                    snapshot=None
                elif snapshot.get('menu_phase','completed') in ('basic','completed'):
                    from .layer_context import validate
                    value=validate(snapshot,pending['session'])
                    # validate already normalizes optional editor metadata.
                    prepared=(value,value.get('shape_editor',{'available':False}))
                saved=copy.deepcopy(prepared) if prepared is not None else None
                # A replacement during parsing may describe a different selection.
                # Neither cache nor send the superseded packet to the native menu.
                if version(source.stat())!=key:
                    self._menu_context_file_cache=None
                    return
                self._menu_context_file_cache=(pending,key,snapshot,saved)
        except (OSError,ValueError,KeyError,TypeError,RecursionError):
            snapshot=prepared=None
        if snapshot is None and (pending.get('acked') or pending.get('applied_phase') or
                not pending.get('ack_deadline') or time.monotonic()<=pending['ack_deadline']):
            return
        timing=self._apply_menu_context(pending,snapshot,prepared,poll_started)
        if timing:
            # NTFS last-write time is a boundary, not proof of rename or
            # notification time. Discard both intervals on clock disagreement.
            if observed_ns is not None:
                selected=snapshot.get('plugin_time_ms')
                if type(selected) in (int,float):
                    modified=key[2]/1_000_000
                    observed=observed_ns/1_000_000
                    if selected<=modified<=observed<selected+60000:
                        timing['selection_to_file_ms']=round(modified-selected,1)
                        timing['file_to_poll_ms']=round(observed-modified,1)
            # Persist only after releasing the menu lock, never on the hook thread.
            self.hook_event_log.append('menu.data_ready',**timing)

    def _menu_data_timing(self,pending,phase,snapshot,poll_started):
        # Acknowledgements, native rejection and optional enrichment are not
        # first delivery. Never let an unavailable timer lose an accepted target.
        tick=pending.get('hook_tick_ms')
        if not tick or pending.get('applied_phase'):return None
        try:
            elapsed=self._windows_tick()-tick
            if not 0<=elapsed<60000:return None
            timing={'epoch':pending['epoch'],'hook_tick_ms':tick,'data_ready_ms':elapsed,
                    'menu_phase':phase,'attempt':pending.get('attempt',0)}
            if 'published_clock' in pending:
                timing['after_publish_ms']=round((time.perf_counter()-pending['published_clock'])*1000,1)
            # Overlapping measurements, not additive stages. Only retain
            # bounded durations from this first accepted packet.
            if poll_started is not None:
                apply_ms=round((time.perf_counter_ns()-poll_started)/1_000_000,1)
                if 0<=apply_ms<60000:timing['packet_apply_ms']=apply_ms
            age=self.menu_context_delivery['selection_age_ms']
            if 0<=age<60000:timing['selection_age_ms']=age
            plugin=snapshot.get('timings_ms')
            selection=plugin.get('selection_ms') if isinstance(plugin,dict) else None
            if type(selection) is int and 0<=selection<60000:
                timing['plugin_selection_ms']=selection
                checks=plugin.get('checkpoint_ms')
                paths=plugin.get('menu_path_reads')
                if type(checks) is int and 0<=checks<=selection:
                    timing['checkpoint_ms']=checks
                    # These four intervals partition each poll. Ignore incomplete
                    # or inconsistent details from older or malformed packets.
                    parts={key:plugin.get(key) for key in ('heartbeat_ms','request_ms','cancel_ms','command_ms')}
                    if all(type(ms) is int and ms>=0 for ms in parts.values()) and sum(parts.values())==checks:
                        timing.update(parts)
                    ack=plugin.get('reading_ack_ms')
                    if type(ack) is int and 0<=ack<=selection-checks:timing['reading_ack_ms']=ack
                if type(paths) is int and 0<=paths<60000:timing['menu_path_reads']=paths
            return timing
        except (OSError,TypeError,ValueError):
            return None

    def _invalid_menu_result(self,pending,phase):
        # A terminal response normalized to unavailable cannot be repaired by
        # polling the same file. Never reuse it, even if the clocks catch up.
        if pending.get('applied_phase'):return
        pending['read_stage']='invalid'
        if (phase!='completed' or not pending.get('ack_deadline') or not pending.get('hook_tick_ms')
                or pending.get('hover_return') or pending.get('busy_wake') or pending.get('text_target')
                or getattr(self,'clipboard_epoch',None)==pending['epoch'] or self.stop.is_set()):return
        panel=self.panel_context.current
        if (panel.get('kind')!=('canvas' if pending.get('canvas_read') else 'layers')
                or panel.get('input_focused') or not self._scope()):return
        if self._schedule_menu_context_retry(pending,'invalid-result','图层状态已失效，正在重新读取…',0.04):
            return
        self.menu_context_delivery={'phase':'error','epoch':pending['epoch'],'reason':'invalid-result'}
        self.menu_context_pending=None
        self._emit_menu_context_state(pending['epoch'],'failed','无法核对图层状态，请重新读取',retryable=True)

    @window_transition
    def _apply_menu_context(self,pending,snapshot,prepared,poll_started=None):
        if self.menu_context_pending is not pending:return
        if pending.get('resume'):self.menu_context_pending=None;return
        now=time.monotonic()
        if not self.visible or self.menu_epoch!=pending['epoch']:
            self.menu_context_delivery={'phase':'closed','epoch':pending['epoch']}
            self.menu_context_pending=None;return
        ack_stalled=(not pending.get('acked') and not pending.get('applied_phase')
                     and pending.get('ack_deadline') and now>pending['ack_deadline'])
        if ack_stalled and isinstance(snapshot,dict) and snapshot.get('schema')==1 and (
                snapshot.get('menu_request_id')==pending.get('id') and snapshot.get('session')==pending.get('session')):
            from .layer_context import fresh
            phase=snapshot.get('menu_phase','completed')
            if phase in ('reading','error') or (phase in ('basic','completed') and prepared and fresh(prepared[0])):
                ack_stalled=False
        if now>pending['deadline'] or ack_stalled:
            if not pending.get('applied_phase'):
                # Only the current publication protocol assigns an acknowledgement
                # deadline. Legacy observations expire at their original deadline.
                if pending.get('ack_deadline') and self._schedule_menu_context_retry(pending,'ack-timeout' if ack_stalled else 'timeout',
                        '图层同步较慢，正在重试读取…',0.15):
                    return
                self.menu_context_delivery={'phase':'expired','epoch':pending['epoch'],'attempt':pending.get('attempt',0)}
                self.menu_context_pending=None
                self._emit_menu_context_state(pending['epoch'],'failed',
                    '图层状态读取超时（Photoshop 可能正打开弹窗）',retryable=True)
                return
            self.menu_context_delivery={'phase':'expired','epoch':pending['epoch']}
            self.menu_context_pending=None;return
        if 'id' not in pending or not isinstance(snapshot,dict):return
        try:
            if snapshot.get('menu_request_id')!=pending['id']:return
            phase=snapshot.get('menu_phase','completed')
            if phase=='reading':
                if snapshot.get('schema')==1 and snapshot.get('session')==pending['session'] and not pending.get('applied_phase'):
                    pending['acked']=True
                    # This is read acceptance, NOT a usable layer snapshot.
                    # A fixed deadline from publication cannot be renewed by
                    # repeated markers, heartbeats or an unfinished mutation.
                    pending['deadline']=max(pending['deadline'],pending.get('completion_deadline',pending['deadline']))
                    self.menu_context_delivery={'phase':'reading','epoch':pending['epoch']}
                return
            if phase=='error':
                if snapshot.get('schema')==1 and snapshot.get('session')==pending['session'] and not pending.get('applied_phase'):
                    err=str(snapshot.get('error') or 'Photoshop 正忙').strip()[:120]
                    if self._schedule_menu_context_retry(pending,'uxp-error','Photoshop 正忙，正在重试读取图层…',0.30):
                        return
                    self.menu_context_delivery={'phase':'error','epoch':pending['epoch'],'error':err}
                    self.menu_context_pending=None
                    self._emit_menu_context_state(pending['epoch'],'failed',
                        f'读取图层失败：{err}',retryable=True)
                return
            if phase not in ('basic','completed') or pending.get('applied_phase')==phase:return
            if pending.get('hover_return') and (phase!='completed' or getattr(self,'preview_input_guard',None)
                    or getattr(self,'mask_preview',None) and not self.mask_preview.closed):return
            if pending.get('busy_wake') and (getattr(self,'preview_input_guard',None)
                    or getattr(self,'mask_preview',None) and not self.mask_preview.closed):return
            from .layer_context import fresh,flags
            if prepared is None:return
            if not pending.get('applied_phase'):pending['read_stage']='filtered'
            value,shape=prepared
            if not value.get('plugin_time_ms'):
                return self._invalid_menu_result(pending,phase)
            if not fresh(value):
                if not pending.get('applied_phase'):pending['read_stage']='stale'
                return
            from .layer_context import empty_canvas_target
            if value.get('kind') in ('unknown','none') and not (
                    empty_canvas_target(value) and (pending.get('canvas_read') or value.get('quick_mask'))):
                if not pending.get('applied_phase'):pending['read_stage']='no_target'
                return
            if pending.get('applied_phase')=='basic' and any(
                    value.get(key)!=(self.menu_layer_context or {}).get(key) for key in ('session','document_id','layer_ids')):
                self.menu_context_pending=None;return
            panel=self.panel_context.current
            text_target=pending.get('text_target')
            if text_target and (value.get('kind')!='smart' or any(value.get(key)!=expected for key,expected in text_target.items())):
                self.menu_context_pending=None;return
            panels=('generic','canvas','layers') if text_target else ('canvas',) if pending.get('canvas_read') else ('layers',)
            blocked=('panel' if panel.get('kind') not in panels else 'input' if panel.get('input_focused')
                     else 'foreground' if not self._scope() else None)
            if blocked:
                if not pending.get('applied_phase'):pending['read_stage']=blocked
                return
            active=not text_target and shape_editor_allowed(panel,shape,True,value)
            envelope={'epoch':pending['epoch'],'flags':flags(value),'shape':shape if active else {'available':False}}
            if panel.get('kind')=='layers' and value.get('gradient_invitation') and (active or value['kind'] in ('pixel','text','group','smart','adjustment')):
                envelope['gradient_invitation']=value['gradient_invitation']
            if panel.get('kind')=='layers' and value.get('gradient_map') is True and gradient_map_trial():
                envelope['gradient_map']=True
            if pending.get('hover_return'):envelope.update(hover_return=True,next_epoch=self.menu_epoch+1)
            if pending.get('busy_wake'):envelope.update(busy_wake=True,next_epoch=self.menu_epoch+1)
            payload=json.dumps(envelope).encode('utf-8')
            editor_omitted=len(payload)+1>MAX_CONTEXT_PACKET_BYTES
            if editor_omitted:
                # Optional editor data must not strand fresh basic layer
                # actions. No PS request is retried or snapshot age extended.
                active=False
                payload=json.dumps({**envelope,'shape':{'available':False}}).encode('utf-8')
            accepted=bool(self._menu_packet(0x4d435458,payload))
            if not pending.get('applied_phase'):pending['read_stage']='accepted' if accepted else 'rejected'
            self.menu_context_delivery={'phase':'applied' if accepted else 'native-rejected','epoch':pending['epoch'],
                'menu_phase':phase,'kind':value['kind'],'selection_count':len(value['layer_ids']),
                'packet_bytes':len(payload)+1,'selection_age_ms':max(0,round(wall_time_ms(time.time)-value['plugin_time_ms'])),
                'accepted':accepted,'editor_omitted':editor_omitted,'request_id':pending['id']}
            if accepted:
                timing=self._menu_data_timing(pending,phase,snapshot,poll_started)
                if timing:pending['first_delivery']=timing
                if pending.get('first_delivery'):
                    self.menu_context_delivery.update({k:v for k,v in pending['first_delivery'].items()
                                                       if k in ('data_ready_ms','after_publish_ms','packet_apply_ms','plugin_selection_ms')})
                if pending.get('hover_return'):self.menu_epoch+=1
                if pending.get('busy_wake'):
                    self.menu_epoch+=1;self.hold_active=False
                    pending['epoch']=self.menu_epoch;pending.pop('busy_wake',None)
                    self.menu_context_delivery['epoch']=self.menu_epoch
                self.menu_layer_context=dict(value);self.color_editor_active=active
                if phase=='basic' and panel.get('kind')=='layers':
                    self._warm_gradient_window(value)
                # A new MenuHost can still have the startup "no document"
                # status when the first fresh selection arrives. Wake the
                # regular status publisher once, without granting any actions
                # from a cached title or blocking the layer reader on IPC.
                refresh_status = (not pending.get('applied_phase') and value.get('layer_ids')
                                  and self.process is not self.menu_document_host and self.status_changed)
                if phase=='completed':self.menu_context_pending=None
                else:
                    pending['applied_phase']=phase
                    # A matching fresh basic result proves acceptance. Give its
                    # optional read a bounded completion window; never rewrite
                    # the request expiry or extend any modifying operation.
                    pending['deadline']=max(pending['deadline'],pending.get('completion_deadline',pending['deadline']))
                self._native_config()
                if refresh_status:
                    self.status_changed()
                return timing
        except (OSError,ValueError,KeyError):return

    def require_menu_layer_target(self,name,target):
        from .commands import SHAPE_TOOLS
        if name in SHAPE_TOOLS and (not self.visible or not self.panel_context or self.panel_context.current['kind']!='canvas'):
            from .tasks import TaskCancelled
            raise TaskCancelled('形状工具仅在画布菜单可用')
        if name in ('shape.paint','shape.copyPaint','shape.pastePaint') and not getattr(self,'color_editor_active',False):
            from .tasks import TaskCancelled
            raise TaskCancelled('形状颜色仅在图层面板菜单可用；本次未修改')
        if name=='gradient.pasteLayers' and (not self.visible or not self.panel_context or self.panel_context.current['kind']!='layers'):
            from .tasks import TaskCancelled
            raise TaskCancelled('请从 Photoshop 图层面板菜单粘贴渐变；本次未修改')
        if self.layer_context_provider:
            from .layer_context import require_menu_target
            require_menu_target(self.menu_layer_context,name,target)

    def context(self):
        return self.open(context=True)

    @window_transition
    def require_home(self):
        self.require_action_focus(allow_home=True)
        from .photoshop_windows import workspace_root
        root = workspace_root(self.gui, self.target or self.gui.GetForegroundWindow())
        if not root or not self.panel_context or not self.panel_context.home_visible(root):
            raise RuntimeError('Photoshop 已离开首页，请重新打开菜单选择操作')
        return root

    @window_transition
    def new_document(self):
        root = self.require_home()
        self.hide()
        from .native_commands import open_new_dialog
        return open_new_dialog(self.gui, root)

    def _activate_held_menu(self):
        # Only a deliberate pin or chooser takes focus. A chord may cancel
        # the transient popup before Windows would deliver its activation.
        if (self.visible and self.gui.GetWindow(self.hwnd,4)==self.target and
                self._workspace_root(self.gui.GetForegroundWindow())==self.target):
            try:self.gui.SetForegroundWindow(self.hwnd)
            except Exception:logging.debug('Windows declined Caps activation',exc_info=True)

    @window_transition
    def hold_begin(self, cursor=None, *, trigger_tick=0, menu_request=0, input_guard=None):
        try:
            if self.caps_tip_visible:
                self.update_shortcut_tip(False)
            if menu_request and self.cancelled_opening == menu_request:
                return {"message": "已取消打开操作菜单"}
            if self.visible:
                self.hide()
            self.opening_menu = None
            self.edit_activation=None
            result=self.open(hold=True,origin=cursor,activate=False,trigger_tick=trigger_tick)
            if (self.visible and trigger_tick and isinstance(input_guard,dict) and
                    all(type(input_guard.get(k)) is int and 0<input_guard[k]<2**63 for k in ('control','edit','edit_epoch'))):
                self.edit_activation=(self.menu_epoch,self.target,self.hwnd,trigger_tick,input_guard)
            if menu_request and self.visible:
                self.opening_menu = (menu_request, self.menu_epoch)
            self.hold_active = True
            return result
        finally:
            # Retire the hook's early Esc even if the target refused to open.
            if menu_request:
                self.menu_ack = menu_request
                self._native_config()

    @window_transition
    def _discard_layer_tab(self, stage=None):
        current=getattr(self,'layer_tab_stage',None)
        if not current or stage is not None and stage!=current:return
        self.layer_tab_stage=None
        if current[1:3]==(self.menu_epoch,self.hwnd) and self.gui.IsWindow(self.hwnd):
            try:self.gui.ShowWindow(self.hwnd,0)
            finally:self.gui.EnableWindow(self.hwnd,True)

    def _layer_tab_current(self,event):
        root,panel,tick=event['root'],event['panel'],event['tick']
        if (not self.input_focus or not self.panel_context or self.visible or self.hold_active or
                self.preview_input_guard or self.menu_tools_active or self.typeset_open or self.stop.is_set() or
                not self.settings.get('enabled') or not self.settings.get('ime_hook',True) or
                self.settings['shortcuts']['toggle']!='tab' or
                self._workspace_root(self.gui.GetForegroundWindow())!=root or
                self.input_focus.native_epoch!=event['epoch']):return False
        sample=self.input_focus.native_sample()
        if (not sample.get('workspace') or sample.get('blocked') or sample.get('root')!=root or
                self.gui.GetClassName(panel)!='PSViewC' or self.gui.GetAncestor(panel,3)!=root or
                not self.gui.IsWindowVisible(panel) or not self.gui.IsWindowEnabled(panel)):return False
        get=self.input_focus.user.GetPropW
        ctrl=get(root,'PhotoshopMenu.InputContext.Window.v1')
        if (not ctrl or get(ctrl,'PhotoshopMenu.InputContext.Owner.v1')!=os.getpid() or not self.frame_host or
                get(ctrl,'PhotoshopMenu.Tab.EditHost.v2')!=self.frame_host):return False
        identity=event['identity']
        if event['phase']==1:
            return (0<=self._windows_tick()-tick<=TAB_QUEUE_DEADLINE_MS and sample.get('focus')==identity and sample.get('class')=='Edit' and
                    self.gui.GetParent(identity)==panel and self.gui.GetDlgCtrlID(identity) in (6093,6097,6092,6037,6038))
        # PS must have posted inside its queue window. Once it has done so,
        # validate the age of the receipt independently on both sides of the
        # owner change. A slow SetWindowLong cannot extend either deadline.
        stamp=get(ctrl,'PhotoshopMenu.Tab.Tick.v1')
        epoch=get(ctrl,'PhotoshopMenu.Tab.PressEpoch.v2')
        return (event['phase']==2 and sample.get('focus')==panel and sample.get('state')!='input' and
                stamp and 0<=stamp-tick<=TAB_QUEUE_DEADLINE_MS and 0<=self._windows_tick()-stamp<=250 and epoch and
                get(ctrl,'PhotoshopMenu.Tab.PressId.v2')==identity and
                get(ctrl,'PhotoshopMenu.Tab.LayerTick.v1')==identity and
                get(ctrl,'PhotoshopMenu.Tab.PressTime.v2')==tick and
                get(ctrl,'PhotoshopMenu.Tab.PressFocus.v2')==panel and
                get(ctrl,'PhotoshopMenu.FrameKey.Current.v1')==epoch and
                get(ctrl,'PhotoshopMenu.Tab.PressId.v2')==identity)

    @window_transition
    @per_monitor_dpi
    def layer_tab(self,event):
        tick,phase=event['tick'],event['phase']
        stage=self.layer_tab_stage
        if stage and stage[0]!=tick:
            if not phase or stage[0]>tick:return
            self._discard_layer_tab()
            stage=None
        try:
            if not phase or not self._layer_tab_current(event):
                if stage:self._discard_layer_tab(stage)
                return
            # Inline rename can own IME candidates. Start rendering it only
            # on the DLL's confirmation, still before joining PS's queue.
            if not stage and self.hwnd and self.menu_context_requester and not self.gui.IsWindowVisible(self.hwnd):
                self._open(hold=True,origin=event['cursor'],activate=False,trigger_tick=tick,stage_panel=event['panel'])
                stage=self.layer_tab_stage
                if phase==1:
                    timer=threading.Timer(max(.001,(tick+TAB_QUEUE_DEADLINE_MS-self._windows_tick())/1000),self._discard_layer_tab,(stage,))
                    timer.daemon=True
                    timer.start()
            if phase==1:
                return
            if stage:
                if (stage!=(tick,self.menu_epoch,self.hwnd,event['root'],event['panel']) or
                        self.gui.GetWindow(self.hwnd,4) or not self.gui.IsWindowVisible(self.hwnd)):
                    self._discard_layer_tab(stage)
                    return
                panel=self.panel_context.snapshot(event['root'])
                if panel.get('input_focused') or not self._layer_tab_current(event):
                    self._discard_layer_tab(stage)
                    return
                if panel.get('kind')!='layers':
                    self._discard_layer_tab(stage)
                    stage=None
            if stage:
                import win32con
                self.gui.SetWindowLong(self.hwnd,win32con.GWL_HWNDPARENT,event['root'])
                if self.gui.GetWindow(self.hwnd,4)!=event['root'] or not self._layer_tab_current(event):
                    self._discard_layer_tab(stage)
                    return
                self.gui.EnableWindow(self.hwnd,True)
                if not self.gui.IsWindowEnabled(self.hwnd):raise RuntimeError('Tab activation failed')
                self.layer_tab_stage=None
                self.visible=self.hold_active=True
                self.restore_pending=False
                self.opening_menu=None
                self.menu_context_pending={'epoch':self.menu_epoch,'unpublished':True,'deadline':time.monotonic()+10,
                                           'shape_not_before_ms':int(time.time()*1000)+40,'hook_tick_ms':tick}
                self.menu_context_delivery={'phase':'queued','epoch':self.menu_epoch}
                self.layer_wake.set()
                self.preview_pending_feedback()
                self._native_config()
            else:
                self.hold_begin(cursor=event['cursor'],trigger_tick=tick)
            self.hold_pin()
            logging.info('Layer Tab confirmed: staged=%s elapsed=%sms',bool(stage),self._windows_tick()-tick)
        except Exception:
            self._discard_layer_tab()
            raise

    @window_transition
    def recover_tab(self, cursor=None, *, input_guard=None, trigger_tick=0):
        # PS consumed the down. There is no hook release to wait for. Open
        # and pin under one lock, without replacing a newer menu or drag.
        ignored = {"message": "已忽略过期的 Tab 事件"}
        if (self.visible or self.hold_active or self.preview_input_guard or not self.input_focus or
                not isinstance(input_guard,dict) or
                any(type(input_guard.get(k)) is not int for k in ('root','focus','epoch')) or
                input_guard['root']<=0 or input_guard['focus']<=0 or input_guard['epoch']<0 or
                not trigger_tick or not 0 <= self._windows_tick() - trigger_tick <= 250 or cursor is None):
            return ignored
        context = self.input_focus.shortcut_context()
        state = context.get('state')
        if state not in ('non-input','unknown'):
            return ignored
        if state == 'non-input' and input_guard != {k:context.get(k) for k in ('root','focus','epoch')}:
            return ignored
        # Native text entry/composition can start after the hook classified the
        # press. It vetoes recovery even if the focus worker still says non-input.
        from .input_focus import blocks_input_recovery
        ime_report = dict(getattr(getattr(self, 'input_language', None), 'report', {}) or {})
        if blocks_input_recovery(ime_report,require_observation=state=='unknown'):
            return ignored
        sample = self.input_focus.native_sample()
        fg = self.gui.GetForegroundWindow()
        fg_root = fg if fg == input_guard['root'] else self._workspace_root(fg)
        if (not sample.get('workspace') or sample.get('blocked') or sample.get('state')=='input' or
                fg_root != input_guard['root'] or
                any(sample.get(k) != input_guard[k] for k in ('root','focus')) or
                self.input_focus.native_epoch != input_guard['epoch']):
            return ignored
        self.hold_begin(cursor=cursor, trigger_tick=trigger_tick)
        return self.hold_pin()

    @window_transition
    def hold_release(self, cursor=None):
        if not self.hold_active or not self.visible:
            return {"message": "操作菜单已收起"}
        self.hold_active = False
        if not self._scope():
            return self.hide(restore=False)
        # Resolve the physical cursor against rendered row rectangles in the
        # menu process; keyboard selection and stale hover never execute.
        if cursor is None:
            # Compatibility callers still resolve in the renderer; production
            # hook releases provide a frozen physical-key-up position.
            self._menu_message(self.hwnd, 0x800e, 0, 0)
        else:
            self._menu_message(self.hwnd, 0x8015, cursor[0], cursor[1])
        return {"message": "已结束菜单选择"}

    def _await_edit_key(self):
        # A queued Esc still belongs to the Layers edit. The menu can paint
        # immediately, but must not take keyboard focus ahead of Photoshop.
        epoch,root,menu,tick,guard=self.edit_activation
        if (not self.visible or (epoch,root,menu)!=(self.menu_epoch,self.target,self.hwnd) or
                not self.input_focus or not 0<=self._windows_tick()-tick<=TAB_QUEUE_DEADLINE_MS or
                self._workspace_root(self.gui.GetForegroundWindow())!=root or self.gui.GetWindow(menu,4)!=root):
            return False
        get=self.input_focus.user.GetPropW
        ctrl=guard['control']
        if (get(root,'PhotoshopMenu.InputContext.Window.v1')!=ctrl or
                get(ctrl,'PhotoshopMenu.InputContext.Owner.v1')!=os.getpid() or not self.frame_host or
                get(ctrl,'PhotoshopMenu.FrameKey.Host.v1')!=self.frame_host):return False
        current=get(ctrl,'PhotoshopMenu.FrameKey.Current.v1')
        if not current:return False
        if current==guard['edit_epoch']:return True
        sample=self.input_focus.native_sample()
        if (sample.get('root')==root and sample.get('workspace') and not sample.get('blocked') and
                (sample.get('focus')==guard['edit'] or (sample.get('state')!='input' and
                 sample.get('class') in ('Photoshop','PSViewC'))) and
                get(ctrl,'PhotoshopMenu.FrameKey.Current.v1')==current):
            self._activate_held_menu()
        return False

    @window_transition
    def hold_pin(self):
        if not self.visible or not self.hold_active:
            return {"message": "操作菜单已收起"}
        if not self._scope():
            return self.hide(restore=False)
        cancelled = self.cancelled_opening
        if cancelled and self.opening_menu == (cancelled, self.menu_epoch):
            return self.hide(restore=False, menu_request=cancelled)
        self.hold_active = False
        self._menu_message(self.hwnd, 0x8010, 1, 0)
        if self.edit_activation:
            if self._await_edit_key():self.window_wake.set()
            else:self.edit_activation=None
        else:self._activate_held_menu()
        return {"message": "操作菜单已固定"}

    @window_transition
    def hold_cancel(self):
        if self.hold_active:
            return self.hide(restore=False)
        return {"message": "操作菜单已收起"}

    @window_transition
    def begin_shape_draw(self,epoch):
        if not self.visible or epoch!=self.menu_epoch or not self.target or not self.hwnd:
            raise RuntimeError('形状菜单已关闭')
        # Publish before hiding. Photoshop may still be switching tools when
        # the first canvas press arrives. Only this menu can release it.
        self.shape_draw=(epoch,self.target,self.hook_generation,False)
        self._native_config()

    @window_transition
    def finish_shape_draw(self,epoch,verified):
        draw=self.shape_draw
        if not draw or draw[0]!=epoch:return
        self.shape_draw=None
        if (verified and not self.visible and draw[:3]==(self.menu_epoch,self.target,self.hook_generation)
                and self.gui.GetForegroundWindow()==self.target and self.gui.IsWindowEnabled(self.target)):
            self.shape_draw=(*draw[:3],True)
        self._native_config()

    def group_menu_idle(self):
        # The asyncio thread may only take this shortcut without waiting.
        # Any transition or active UI is rechecked on the normal worker.
        if not self.window_lock.acquire(blocking=False):
            return False
        try:
            return self._group_menu_idle_locked()
        finally:
            self.window_lock.release()

    @window_transition
    def hide_for_group_shortcut(self):
        if not self._group_menu_idle_locked():
            return self.hide()

    def _group_menu_idle_locked(self):
        # Most direct chords start with Photoshop already focused. Avoid a
        # cross-process ShowWindow, hotkey reconfiguration and layer wake
        # only when there is absolutely no active menu state to retire.
        return not (self.visible or self.opening_menu or self.hold_active or self.restore_pending
                or self.menu_context_pending or self.menu_context_active or self.menu_tools_active
                or self.layer_tab_stage or self.edit_activation or self.preview_input_guard
                or getattr(self,'mask_preview',None) or getattr(self,'color_editor_active',False) or self.text_tool_owner
                or self.typeset_open or self.canvas_shape_epoch is not None
                or not self.hwnd or not self.gui.IsWindow(self.hwnd)
                or self.gui.IsWindowVisible(self.hwnd)
                or not self.target or self.gui.GetForegroundWindow()!=self.target)

    @window_transition
    def hide(self, restore=True, *, menu_request=0):
        if not menu_request:self._discard_layer_tab()
        if menu_request and (not self.visible or self.opening_menu != (menu_request, self.menu_epoch)):
            return {"message": "已忽略旧菜单事件"}
        self.edit_activation=None
        self.opening_menu = None
        preview=getattr(self,'mask_preview',None)
        if preview:
            preview.cancel()
            # Explicit close hides immediately. Cancellation/restoration keeps
            # its original transaction and remains observable in the backend.
            preview.feedback_shown=True

        # Hiding the window can activate a different application's window.
        # Capture ownership before ShowWindow, including ImGui submenus.
        foreground = self.gui.GetForegroundWindow()
        owned_foreground = self._is_menu_window(foreground)
        input_panel_closed = self.menu_tools_active
        # A focus-neutral close must not strand our own hidden foreground.
        # Preserve session ownership until an actual foreign foreground is
        # observed; restore controls focus movement, not session validity.
        self.restore_pending = bool(owned_foreground and self.target)
        self.visible = False
        self.hold_active = False
        self.menu_context_pending = None
        if not (preview and preview.phase == 'commit'):
            self.color_editor_active = False
        self.layer_wake.set()
        self.menu_tools_active = False
        self.dimension_open = False
        self._dimension_binding = None
        self.text_tool_owner = self.text_tool_foreground = None
        self.typeset_open = False
        if getattr(self,'canvas_shape_epoch',None)==self.menu_epoch:
            self.canvas_shape_epoch=None
            self.notify({'action':'canvas.shape.cancel','params':{'epoch':self.menu_epoch}})
        if self.hwnd and self.gui.IsWindow(self.hwnd):
            self.gui.ShowWindow(self.hwnd, 0)
        self._native_config()
        # SetForegroundWindow during pin can complete inside ShowWindow.
        # Only our just-hidden menu may hand focus back to its PS owner.
        if restore and not owned_foreground and foreground == self.target and self.hwnd:
            owned_foreground = self.gui.GetForegroundWindow() == self.hwnd
            self.restore_pending = bool(owned_foreground and self.target)
        if restore and owned_foreground and self._is_photoshop(self.target):
            try:
                if hasattr(self.gui,'PostMessage'):
                    self.gui.PostMessage(self.hwnd,0x8019,self.target,0)
                else:self.gui.SetForegroundWindow(self.target)
                if input_panel_closed and self.input_language:self.input_language.edit_end()
            except Exception:
                logging.info('Photoshop focus restore refused: before=%s target=%s', foreground, self.target)
        self.preview_pending_feedback()
        logging.info('Menu hidden: restore=%s before=%s after=%s', restore, foreground, self.gui.GetForegroundWindow())
        return {"message": "操作菜单已收起"}

    @window_transition
    def hide_if_epoch(self,epoch,restore=True):
        if self.visible and self.menu_epoch==epoch:return self.hide(restore=restore)

    def dismiss(self):
        with self.window_lock:
            if self.keep_typeset():return {'message':'文字排版草稿已保留'}
            inspection=getattr(self,'_stability_inspection',None)
            if inspection and not self._is_photoshop(self.gui.GetForegroundWindow()):
                try:
                    inspection['check']()
                    return {'message':'后台只读菜单测试继续'}
                except RuntimeError:pass
        return self.hide(restore=False)

    @window_transition
    def finish_preview_focus(self, preview):
        """Complete only our hidden-menu handoff after a known host terminal."""
        if (getattr(self,'mask_preview',None) is not preview or self.visible
                or not self.restore_pending or not self.target):return
        foreground=self.gui.GetForegroundWindow()
        if self._is_photoshop(foreground):
            self.restore_pending=False;return
        if not self._is_menu_window(foreground):
            self.restore_pending=False;return
        if not self._is_photoshop(self.target):return
        # No foreign application is activated over; a refused OS request does
        # not justify injected keys, thread attachment or retry loops.
        try:
            if self.hwnd and hasattr(self.gui,'SendMessageTimeout'):
                self.gui.SendMessageTimeout(self.hwnd,0x8019,self.target,0,2,100)
            else:self.gui.SetForegroundWindow(self.target)
        except Exception:logging.info('Preview focus handoff was refused')
        after=self.gui.GetForegroundWindow()
        if self._is_photoshop(after):self.restore_pending=False
        logging.info('Preview terminal focus handoff: before=%s after=%s target=%s',foreground,after,self.target)

    @window_transition
    def toggle(self, *, trigger_tick=0):
        if self.visible:
            # Closing is a menu action, not a script action: text-input guards
            # must not prevent CapsLock from closing a paused menu.
            if not self._scope():
                raise RuntimeError('请先让 Photoshop 或其菜单获得焦点')
            if getattr(self,'menu_tools_active',False):return self.hide()
            if getattr(self,'color_editor_active',False):
                self._menu_message(self.hwnd,0x8016,0,0)
                return {'message':'已结束形状颜色调整'}
            return self.hide()
        return self.open(trigger_tick=trigger_tick)

    def close(self):
        self.stop.set()
        self.pattern_pool.shutdown(wait=False, cancel_futures=True)
        self.layer_wake.set()
        self.window_wake.set()
        for guard in (self.input_language,self.input_focus):
            if guard:guard.wake.set()
        if self.input_language:self.input_language.thread.join(2)
        if self.input_focus:self.input_focus.thread.join(2)
        if self.native:
            try:
                self.native.stdin.close()
                self.native.wait(3)
            except (OSError, subprocess.TimeoutExpired):
                self.native.terminate()
                self.native.wait(3)
            self.native.stdout.close()
        for name in ("thread", "monitor", "layer_monitor"):
            if getattr(self, name, None):
                getattr(self, name).join(2)
        if self.process and self.process.poll() is None:
            if self.hwnd and self.gui.IsWindow(self.hwnd):
                self.gui.PostMessage(self.hwnd, 0x0010, 0, 0)
            try:
                self.process.wait(3)
            except subprocess.TimeoutExpired:
                self.process.terminate()
                self.process.wait(3)
        if self.icons:
            self.icons.close()
        if self.menu_thread:
            self.menu_thread.join(2)
        if self.process:
            for stream in (self.process.stdin, self.process.stdout):
                if stream:
                    stream.close()


class Tray:
    UPDATE_MESSAGE = 0x8001  # WM_APP + 1 on the tray's own window

    BALLOON_CLICK = 0x405  # NIN_BALLOONUSERCLICK, legacy tray callback format
    RESPECT_QUIET_TIME = 0x80

    def __init__(self, notify, runtime=None):
        self.notify, self.hwnd = notify, None
        self.notification_dir = Path(runtime) / "update-notifications" if runtime else None
        self.notified_versions = set()
        self.ready = threading.Event()
        self.error = ""
        self.update_version = ""
        self.warning = ""
        self.paused = False

    def set_paused(self, paused):
        paused = bool(paused)
        if self.paused == paused:
            return
        self.paused = paused
        hwnd = self.hwnd
        if hwnd:
            import win32gui
            try:
                win32gui.PostMessage(hwnd, self.UPDATE_MESSAGE, 0, 0)
            except win32gui.error:
                if win32gui.IsWindow(hwnd):
                    logging.exception("Tray pause notification failed")

    def set_warning(self, message):
        message = str(message or "")
        if self.warning == message:
            return
        self.warning = message
        hwnd = self.hwnd
        if hwnd:
            import win32gui
            try:
                win32gui.PostMessage(hwnd, self.UPDATE_MESSAGE, 0, 0)
            except win32gui.error:
                if win32gui.IsWindow(hwnd):
                    logging.exception("Tray warning notification failed")

    def _notify_update(self, shell, available, icons, dpi):
        # Run only on the tray thread, after Explorer has accepted the icon.
        if not self.notification_dir or not available or available in self.notified_versions:
            return
        from .application_updates import version
        try:
            if version(available) <= version(APP_VERSION):
                return
            marker = self.notification_dir / (available + ".json")
            if marker.is_file():
                self.notified_versions.add(available)
                return
            title = f"151500px-menu v{available} 已发布"
            body = "点击查看更新内容和安装选项"
            try:
                # A dedicated large app icon keeps the smaller tray dot intact.
                shown = show_update_banner(self.hwnd, title, body, icons.load(max(32, round(32 * dpi / 96))))
            except (OSError, ValueError, AttributeError, ctypes.ArgumentError):
                logging.warning("Custom update icon unavailable", exc_info=True)
                shown = False
            if not shown:
                info = (self.hwnd, 1, shell.NIF_INFO, 0, 0, "", body, 10000,
                        title, shell.NIIF_INFO | self.RESPECT_QUIET_TIME)
                shell.Shell_NotifyIcon(shell.NIM_MODIFY, info)
            self.notified_versions.add(available)
            from .settings import atomic_json
            atomic_json(marker, {"version": available})
            logging.info("Submitted Windows update notification for %s", available)
        except Exception:
            # A failed balloon must never affect registration or the update dot.
            logging.exception("Windows update notification failed for %r", available)

    def set_update_version(self, version):
        if self.update_version == version and (not self.notification_dir or not version or version in self.notified_versions):
            return
        self.update_version = version
        hwnd = self.hwnd
        if hwnd:
            import win32gui
            try:
                win32gui.PostMessage(hwnd, self.UPDATE_MESSAGE, 0, 0)
            except win32gui.error:
                if win32gui.IsWindow(hwnd):
                    logging.exception("Tray update notification failed")

    def start(self):
        self.thread = threading.Thread(target=self._run, name="photoshop-tray", daemon=True)
        self.thread.start()
        self.ready.wait(3)

    def _run(self):
        import win32api
        import win32con as c
        import win32gui as g
        icon_added = False
        icons = WindowIcons()
        instance, name = win32api.GetModuleHandle(None), "PhotoshopMenuTray"
        taskbar_created = g.RegisterWindowMessage("TaskbarCreated")
        icons.u.SetTimer.argtypes, icons.u.SetTimer.restype = [W.HWND, ctypes.c_size_t, W.UINT, W.LPVOID], ctypes.c_size_t
        icons.u.KillTimer.argtypes, icons.u.KillTimer.restype = [W.HWND, ctypes.c_size_t], W.BOOL
        retries = 0
        def add_icon():
            nonlocal icon_added, retries
            icons.u.KillTimer(self.hwnd, 1)
            try:
                tray_dpi = icons.u.GetDpiForWindow(g.FindWindow('Shell_TrayWnd', None)) or 96
                version = self.update_version
                tray_icon = icons.load(max(16, round(16 * tray_dpi / 96)), TRAY_UPDATE_ICON_PATH if version else TRAY_ICON_PATH)
                tip = f"151500px-menu v{APP_VERSION}"
                if self.paused:
                    tip += "\n扩展已暂停（后台运行中）"
                if version:
                    tip += f"\n可更新至 v{version}"
                if self.warning:
                    tip += f"\n{self.warning}"
                tip = tip[:127]
                data = (self.hwnd, 1, g.NIF_ICON | g.NIF_MESSAGE | g.NIF_TIP, c.WM_USER + 1, tray_icon, tip)
                if icon_added:
                    try:
                        g.Shell_NotifyIcon(g.NIM_MODIFY, data)
                    except Exception:
                        g.Shell_NotifyIcon(g.NIM_ADD, data)
                else:
                    g.Shell_NotifyIcon(g.NIM_ADD, data)
                icon_added, self.error = True, ""
                if version == self.update_version:
                    self._notify_update(g, version, icons, tray_dpi)
            except Exception as exc:
                self.error = str(exc)
                logging.exception("Tray icon registration failed")
                if retries:
                    retries -= 1
                    if not icons.u.SetTimer(self.hwnd, 1, 1000, None):
                        self.error += "; tray retry timer failed"
        def procedure(hwnd, message, wparam, lparam):
            nonlocal retries
            if message in (taskbar_created, self.UPDATE_MESSAGE):
                retries = 5
                add_icon()
                return 0
            if message == c.WM_TIMER and wparam == 1:
                add_icon()
                return 0
            if message == c.WM_USER + 1:
                if lparam == self.BALLOON_CLICK and wparam == 1:
                    self.notify("control.updates")
                elif lparam == c.WM_LBUTTONDBLCLK:
                    self.notify("control")
                elif lparam == c.WM_RBUTTONUP:
                    menu = g.CreatePopupMenu()
                    try:
                        label = "打开后台管理"
                        if self.update_version:
                            label += f"（可更新至 v{self.update_version}）"
                        g.AppendMenu(menu, c.MF_STRING, 1, label)
                        g.AppendMenu(menu, c.MF_STRING, 3, "恢复扩展" if self.paused else "暂停扩展（保持后台运行）")
                        g.AppendMenu(menu, c.MF_SEPARATOR, 0, "")
                        g.AppendMenu(menu, c.MF_STRING, 4, "重启后台")
                        g.AppendMenu(menu, c.MF_STRING, 2, "完全退出后台")
                        g.SetForegroundWindow(hwnd)
                        selected = g.TrackPopupMenu(menu, c.TPM_RETURNCMD | c.TPM_RIGHTBUTTON, *win32api.GetCursorPos(), 0, hwnd, None)
                        if selected:
                            action_map = {1: "control", 2: "quit", 3: "toggle_pause", 4: "service.restart"}
                            if selected in action_map:
                                self.notify(action_map[selected])
                        g.PostMessage(hwnd, c.WM_NULL, 0, 0)
                    finally:
                        g.DestroyMenu(menu)
                return 0
            if message == c.WM_CLOSE:
                g.DestroyWindow(hwnd)
                return 0
            if message == c.WM_DESTROY:
                g.PostQuitMessage(0)
                return 0
            return g.DefWindowProc(hwnd, message, wparam, lparam)
        try:
            wc = g.WNDCLASS()
            wc.hInstance, wc.lpszClassName, wc.lpfnWndProc = instance, name, procedure
            wc.hIcon = icons.load(32)
            g.RegisterClass(wc)
            self.hwnd = g.CreateWindow(name, name, 0, 0, 0, 0, 0, 0, 0, instance, None)
            retries = 5
            add_icon()
            self.ready.set()
            g.PumpMessages()
        except Exception as exc:
            self.error = str(exc)
            logging.exception("Tray failed")
        finally:
            if self.hwnd:
                icons.u.KillTimer(self.hwnd, 1)
            if icon_added:
                try:
                    g.Shell_NotifyIcon(g.NIM_DELETE, (self.hwnd, 1))
                except Exception:
                    pass
            self.hwnd = None
            self.ready.set()
            try:
                g.UnregisterClass(name, instance)
            except Exception:
                pass
            icons.close()

    def close(self):
        if self.hwnd:
            import win32gui
            win32gui.PostMessage(self.hwnd, 0x0010, 0, 0)
        if getattr(self, "thread", None):
            self.thread.join(3)
