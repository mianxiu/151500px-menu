"""Local HTTP/WebSocket service and desktop application lifecycle."""
import argparse
import asyncio
import json
import logging
import os
from pathlib import Path
import signal
import subprocess
import sys
import logging.handlers
from urllib.parse import urlparse

from tornado import web, websocket
from .uxp_wake import UxpWake, UxpWakeHandler
from tornado.httpclient import AsyncHTTPClient, HTTPRequest
from .photoshop_bridge import ACTIONS, COMMANDS, PhotoshopBridge, load_scripts
from .uxp_bridge import DIRECT_CLIPBOARD_VERSION, SMART_CLIPBOARD_VERSION, UxpBridge
from .uxp_recovery import CLIPBOARD_ACTIONS
from .layer_labels import LabelPalette
from .commands import PAINT_CLIPBOARD, command_contracts, validate_command
from .desktop import Desktop, Tray
from .control_window import ControlWindow
from .manager_protocol import ManagerProtocol
from .extension_recovery import ExtensionRecovery
from .settings import Settings
from .plugins import Plugins, MAX_PACKAGE
from .paths import ROOT, runtime_dir
from .tasks import TaskStore, TaskCancelled
from .broadcasts import StatusDelivery
from .uxp_management import UxpManager
from .photoshop_launch import PhotoshopLauncher
from .photoshop_com_default import PhotoshopComDefault
from .language import read_language, save_language
from .recent_documents import RecentDocuments
from .application_updates import ApplicationUpdates
from .uxp_auto_update import UxpAutoUpdate
from .filter_install import FilterInstall, PLUGIN_ID as FILTER_ID
from .canvas_install import CanvasInstall
from .diagnostics import Diagnostics,input_report
from .version_health import VersionHealth
from .stability import StabilityTest
from .capabilities import UxpCapabilities
from . import input_service

APP_ID = "photoshop-menu"
from .version import APP_VERSION


def service_identity():
    return {"version": APP_VERSION, "pid": os.getpid(),
            "executable": str(Path(sys.executable).resolve()), "resource_root": str(ROOT)}


def allowed_origin(origin, port):
    try:
        parsed = urlparse(origin)
        return parsed.scheme == "http" and parsed.hostname in ("127.0.0.1", "localhost") and parsed.port in (port, 3001)
    except ValueError:
        return False


class LocalHandler(web.RequestHandler):
    def prepare(self):
        if self.request.host.split(":", 1)[0] not in ("127.0.0.1", "localhost"):
            raise web.HTTPError(403)
        origin = self.request.headers.get("Origin")
        if origin and not allowed_origin(origin, self.application.port):
            raise web.HTTPError(403)


class HealthHandler(LocalHandler):
    def get(self):
        self.write({"ok": True, "app": APP_ID, "ready": self.application.startup_ready(), **service_identity()})


class StatusHandler(LocalHandler):
    async def get(self):
        self.write(await self.application.dispatch("status", {}))


class TasksHandler(LocalHandler):
    def get(self):
        self.write(self.application.tasks.snapshot())


class ServiceHandler(LocalHandler):
    async def post(self):
        try:
            data = json.loads(self.request.body)
            if not isinstance(data, dict) or data.get("action") != "open":
                raise ValueError("未知的服务请求")
            self.write({"ok": True, "data": await self.application.dispatch("control.open", {})})
        except (ValueError, RuntimeError) as exc:
            self.set_status(400)
            self.write({"ok": False, "error": str(exc)})


class WSHandler(websocket.WebSocketHandler):
    # Large annotation groups carry both the editable model and rendered paths.
    # Keep the normal 64 KiB limit unless the connection opens during an
    # active dimension session. Recheck the epoch/action before dispatch.
    @property
    def max_message_size(self):
        tools = getattr(self.application, 'menu_tools', None)
        if getattr(tools, 'dimension_only', False):
            return 2 * 1024 * 1024
        return super().max_message_size

    def check_origin(self, origin):
        return allowed_origin(origin, self.application.port)

    def open(self):
        if self.request.host.split(":", 1)[0] not in ("127.0.0.1", "localhost"):
            self.close(1008, "Local connections only")
            return
        self._requests=set()
        self.application.clients.add(self)
        self.application.status_wake.set()
        self.write_message({"type": "connected", "actions": ACTIONS})

    def on_message(self, message):
        # Returning a pending coroutine makes Tornado serialize this socket's
        # messages. That would queue clicks behind a long PS transaction and
        # prevent even hide/status requests from reaching their own guards.
        if len(self._requests)>=64:
            self.close(1013,'Too many concurrent requests')
            return
        large = len(message if isinstance(message, bytes) else message.encode('utf-8')) > 65536
        if large:
            tools = getattr(self.application, 'menu_tools', None)
            if not getattr(tools, 'dimension_only', False) or self._requests:
                self.close(1009, 'Large message outside dimension editor')
                return
        task=asyncio.create_task(self._dispatch_message(message, large))
        self._requests.add(task)
        task.add_done_callback(self._request_finished)

    def _request_finished(self, task):
        self._requests.discard(task)
        if not task.cancelled() and task.exception():
            logging.error('WebSocket response delivery failed',exc_info=task.exception())

    async def _dispatch_message(self, message, large=False):
        request_id = None
        try:
            data = json.loads(message)
            if not isinstance(data, dict) or not isinstance(data.get("id"), str) or not isinstance(data.get("action"), str):
                raise ValueError("无效请求")
            request_id = data["id"]
            args = data.get("args", {})
            if not isinstance(args, dict):
                raise ValueError("参数必须为对象")
            if large:
                tools = getattr(self.application, 'menu_tools', None)
                params = args.get('params')
                if (data['action'] != 'menu.tools.request' or not isinstance(params, dict)
                        or params.get('action') != 'dimension.apply' or not getattr(tools, 'dimension_only', False)
                        or args.get('menu_epoch') != tools.epoch):
                    raise ValueError('仅接受当前尺寸标注窗口的大批量写入')
            result = await self.application.dispatch(data["action"], args)
            if self.ws_connection:
                await self.write_message({"type": "response", "id": request_id, "ok": True, "data": result})
        except Exception as exc:
            if not isinstance(exc, (ValueError, RuntimeError)):
                logging.exception("Request failed")
            if self.ws_connection:
                await self.write_message({"type": "response", "id": request_id, "ok": False, "error": str(exc) or "操作失败", 'task_id':getattr(exc,'task_id',None)})

    def on_close(self):
        self.application.clients.discard(self)
        if hasattr(self.application,'status_delivery'):self.application.status_delivery.forget(self)


class StaticHandler(web.StaticFileHandler):
    def set_extra_headers(self, path):
        self.set_header("Cache-Control", "no-cache")


class NativeManagerFallbackHandler(web.RequestHandler):
    def get(self, path=""):
        self.set_header("Content-Type", "text/html; charset=utf-8")
        self.set_header("Cache-Control", "no-cache")
        self.write(
            "<!doctype html><meta charset='utf-8'><title>151500px-menu</title>"
            "<body style='font-family:Segoe UI,Microsoft YaHei,sans-serif;padding:24px;color:#222'>"
            "<h3>151500px-menu 后台运行中</h3>"
            "<p>管理界面已迁移至原生桌面窗口，请右键点击系统托盘图标并选择「打开管理窗口」。</p>"
            "</body>"
        )


class PluginPreviewHandler(LocalHandler):
    async def post(self):
        try:
            files = self.request.files.get("file", [])
            if len(files) != 1:
                raise ValueError("请选择一个 ZIP 脚本包")
            result = await asyncio.to_thread(self.application.plugins.prepare, files[0]["body"])
            self.write({"ok": True, "data": result})
        except Exception as exc:
            self.set_status(400)
            self.write({"ok": False, "error": str(exc)})


class PluginExportHandler(LocalHandler):
    async def get(self):
        self.set_header("Content-Type", "application/zip")
        self.set_header("Content-Disposition", 'attachment; filename="photoshop-menu-actions.zip"')
        self.write(await asyncio.to_thread(self.application.plugins.export))


class UxpPreviewHandler(LocalHandler):
    async def post(self):
        try:
            files=self.request.files.get('file',[])
            if len(files)!=1:raise ValueError('请选择一个 UXP ZIP 更新包')
            result=await asyncio.to_thread(self.application.uxp.prepare,files[0]['body'])
            self.write({'ok':True,'data':result})
        except Exception as exc:
            self.set_status(400);self.write({'ok':False,'error':str(exc)})


class UxpExportHandler(LocalHandler):
    async def get(self):
        self.set_header('Content-Type','application/zip')
        self.set_header('Content-Disposition','attachment; filename="photoshop-menu-uxp.zip"')
        self.write(await asyncio.to_thread(self.application.uxp.export))


class Application(web.Application):
    def __init__(self, port, bridge=None, runtime=None):
        self.port = port
        self.runtime = Path(runtime) if runtime else runtime_dir()
        self.bridge = bridge or UxpBridge(task_history=self.runtime / 'task-history.json')
        self.tasks = getattr(self.bridge, 'tasks', None) or TaskStore()
        self.tasks.on_change = self.task_changed
        self.preferences = Settings(self.runtime / "settings.json")
        self.plugins = Plugins(self.runtime / "plugins", ROOT / "jsx")
        self.uxp=UxpManager(self.runtime,ROOT/'uxp/offline-probe')
        self.photoshop_launcher=PhotoshopLauncher(self.runtime,self.photoshop_start_ready)
        self.photoshop_com=PhotoshopComDefault(self.runtime)
        if isinstance(self.bridge,UxpBridge):self.bridge.execution_guard=self.require_uxp_enabled
        if bridge is None:
            self.bridge.replace_scripts(load_scripts(self.plugins.folder()))
        self.clients = set()
        self.stop_event = asyncio.Event()
        self.status_wake = asyncio.Event()
        self.spring_tools = None
        self.desktop = self.tray = None
        self.control = ControlWindow(f"http://127.0.0.1:{port}", self.runtime, ManagerProtocol(self))
        self.panel_lock = asyncio.Lock()
        self.operation_lock = asyncio.Lock()
        self.filter_lock = asyncio.Lock()
        self.filter_installing = False
        self.canvas_lock = asyncio.Lock()
        self.canvas_installing = False
        self._dialog_tasks=set()
        self._tab_chrome_task=None
        self.recent_documents = RecentDocuments()
        self.label_palette = LabelPalette()
        self.uxp_wake = UxpWake()
        if isinstance(self.bridge, UxpBridge):
            self.bridge.transport.wake_plugin = self.uxp_wake.notify
            self.bridge.transport.label_palette = self.label_palette
        self.application_updates = ApplicationUpdates(self.runtime)
        self.uxp_auto=UxpAutoUpdate(self.runtime)
        self.filter_install = FilterInstall(self.runtime, self.uxp.plugin.with_name(FILTER_ID + '_PS'))
        self.canvas_install = CanvasInstall(self.runtime)
        self.diagnostics=Diagnostics(self.runtime,ROOT/"tools/inspect-panels.ps1",port)
        self.stability=StabilityTest(self)
        self.version_health=VersionHealth(self.runtime)
        self.extension_recovery=ExtensionRecovery(self.runtime)
        self.extension_install_state={'active': False, 'phase': 'idle', 'message': ''}
        self._auto_com_checked_pid=None
        self._auto_maintain_at=0.0
        self.health_audit_report=None
        self.updating = False
        self.closing = False
        self.restart_requested = False
        self.restart_preparing = False
        self.headless = self.no_desktop = False
        routes = [
            (r"/uxp-wake", UxpWakeHandler),
            (r"/websocket", WSHandler), (r"/api/health", HealthHandler),
            (r"/api/status", StatusHandler), (r"/api/service", ServiceHandler),
            (r"/api/tasks", TasksHandler),
            (r"/api/plugins/preview", PluginPreviewHandler), (r"/api/plugins/export", PluginExportHandler),
            (r"/api/uxp/preview", UxpPreviewHandler), (r"/api/uxp/export", UxpExportHandler),
        ]
        if (ROOT / "frontend/dist/index.html").is_file():
            routes.append((r"/(.*)", StaticHandler, {"path": str(ROOT / "frontend/dist"), "default_filename": "index.html"}))
        else:
            routes.append((r"/(.*)", NativeManagerFallbackHandler))
        super().__init__(routes, websocket_max_message_size=65536, websocket_ping_interval=20, websocket_ping_timeout=20)

    def startup_ready(self):
        if self.closing:
            return False
        if self.no_desktop or os.name != 'nt':
            return True
        desktop, tray = self.desktop, self.tray
        return bool(desktop and (desktop.photoshop_absent is True or
                    desktop.hwnd and desktop.process and desktop.process.poll() is None)
                    and desktop.native and desktop.native.poll() is None and desktop.ready.is_set()
                    and tray and tray.hwnd and tray.ready.is_set() and tray.thread.is_alive() and not tray.error)

    async def broadcast(self, event):
        if getattr(getattr(self,'stability',None),'active',False):
            if event.get('type')=='operation':event={**event,'busy':True}
            if event.get('type')=='status':event={**event,'data':{**event['data'],'photoshop':{**event['data']['photoshop'],'busy':True}}}
        if self.desktop:
            self.desktop.event(event)
        if not hasattr(self,'status_delivery'):self.status_delivery=StatusDelivery(self.clients)
        self.status_delivery.send(event)

    def task_changed(self, task):
        # COM completion callbacks run on the asyncio thread. The read-only
        # task feed does not query Photoshop or wait on menu/window locks.
        try:loop=asyncio.get_running_loop()
        except RuntimeError:return
        async def publish():
            # In the fast UXP path both notifications can land on the same
            # event loop tick. Only publish the cancellable phase while live.
            if task.get('pre_dispatch') and not self.tasks.preparing(task['id']):
                return
            if self.clients:
                await self.broadcast({'type':'tasks', 'data':self.tasks.snapshot()})
            event = {'type':'operation', 'busy':self.bridge.busy,
                                  'task_id':task['id'], 'state':task['state'],
                                  'queue_ready':False,
                                  'queue_count':len(getattr(self.bridge,'_queue',[]))}
            if isinstance(self.bridge,PhotoshopBridge) and task['id']==self.bridge._active_task_id and task['state'] in ('capturing','running'):
                event['action']=task['action']
            await self.broadcast(event)
        loop.create_task(publish())

    def execution_contracts(self):
        contracts = command_contracts()
        if isinstance(self.bridge, UxpBridge):
            for item in contracts:
                if item['id']=='document.recent':
                    item['version']=3
                    continue
                item.update(channel='uxp-local-files', version=3,
                            target_document='captured-id; same-UXP-session; recheck-inside-modal',
                            cancellation='before-dispatch-only; submitted operation awaits UXP result')
        return contracts

    def require_uxp_enabled(self):
        if self.updating:raise RuntimeError('应用正在更新，本次操作未接受')
        if not self.uxp.enabled:raise RuntimeError('UXP 执行已禁用，请在后台插件管理中启用')
        stability=getattr(self,'stability',None)
        if stability and stability.report.get('native_request',{}).get('phase') in ('submitted','unknown'):
            raise RuntimeError('原生验收请求退出仍未知；保留原报告，未接受新的PS操作')
        if stability and (stability.report.get('original_restore_pending') or stability.report.get('normal_quit',{}).get('phase') in ('submitted','unknown')):
            raise RuntimeError('颜色验收的原稿恢复或正常退出仍待核对；未接受新的PS操作')

    def require_update_idle(self, operation='安装应用更新', *, resume_recovery=False):
        if getattr(self,'filter_installing',False):
            raise RuntimeError('请先完成或取消滤镜安装，再'+operation)
        if getattr(self,'canvas_installing',False):
            raise RuntimeError('请先完成或取消画布组件安装，再'+operation)
        stability=getattr(self,'stability',None)
        if stability and (stability.report.get('original_restore_pending') or stability.report.get('normal_quit',{}).get('phase') in ('submitted','unknown')):
            raise RuntimeError(f'请先核对原稿恢复或正常退出，再{operation}')
        pending=getattr(getattr(self.bridge,'transport',None),'pending',None)
        if (self.updating or self.operation_lock.locked() or getattr(self.bridge,'_queue',[]) or
            self.photoshop_launcher.active or
            (self.bridge.busy or pending and (pending.value or pending.error)) and not resume_recovery):
            raise RuntimeError(f'请先完成当前操作或核对未知结果，再{operation}')
        if self.desktop and self.desktop.visible:raise RuntimeError(f'请先收起操作菜单，再{operation}')

    def check_restart(self, *, recovering=False):
        editor = getattr(self, 'gradient_editor', None)
        if editor and (editor.preview or editor.task and not editor.task.done() or
                       editor.hwnd and editor.phase != 'error'):
            raise RuntimeError('请先退出渐变编辑并等待预览结束，再重启后台')
        if self.stability.active or self.stability.report.get('native_request', {}).get('phase') in ('submitted','unknown'):
            raise RuntimeError('请先完成稳定性测试或核对原生请求，再重启后台')
        if self.application_updates.worker and not self.application_updates.worker.done():
            raise RuntimeError('请先等待应用更新检查或下载完成')
        self.require_update_idle('重启后台', resume_recovery=recovering)

    async def restart_backend(self, *, clean=False):
        # Do not queue multiple launches or race a new write while reading the
        # original receipt. The operation lock remains available to its owner.
        if self.restart_preparing or getattr(getattr(self,'extension_recovery',None),'active',False):
            raise RuntimeError('正在准备重启后台')
        self.restart_preparing = True
        try:
            bridge = self.bridge
            uxp = isinstance(bridge, UxpBridge)
            pending = bridge.transport.pending if uxp else None
            if clean and self.desktop and self.desktop.visible and not getattr(self, '_mask_preview', None):
                if not (self.operation_lock.locked() or (uxp and bridge.has_active_operation())):
                    await asyncio.to_thread(self.desktop.hide, restore=False)
            if clean and uxp and pending and (pending.value or pending.error) and not bridge.has_active_operation():
                if pending.value and pending.matches_disk():
                    result = await bridge.reconcile_result()
                    if result.get('active') and (result.get('state') == 'invalid' or not result.get('session_current')):
                        await bridge.dismiss_pending()
                elif pending.error:
                    await bridge.dismiss_pending()
                await bridge.tasks.flush()
            self.check_restart(recovering=bool(pending and pending.value))
            if uxp and bridge.has_active_operation():
                raise RuntimeError('Photoshop 调用仍在执行，已保留当前任务，请等待退出后重启')
            if pending and pending.value:
                if not pending.matches_disk():
                    raise RuntimeError('待核对记录已变化，保留原记录并停止重启')
                await bridge.reconcile_result()
                await bridge.tasks.flush()
            editor = getattr(self, 'gradient_editor', None)
            if editor and editor.hwnd:
                await editor.flush_draft()
            # Revalidate after every asynchronous recovery step. No stale
            # busy flag is cleared by force and no command is submitted again.
            resume = uxp and bridge.can_resume_reconciliation()
            self.check_restart(recovering=resume)
            if self.closing or uxp and bridge.has_active_operation():
                raise RuntimeError('后台正在退出或 Photoshop 调用仍在执行')
            self.restart_via_desktop = True
            self.restart_clean = True
            self.restart_requested = self.closing = True
            asyncio.get_running_loop().call_later(.2, self.stop_event.set)
            if clean:
                return {'message': '正在彻底清理并重启后台，原任务将继续核对' if resume else '正在彻底清理并重启后台'}
            return {'message': '后台正在重启，原任务将继续核对' if resume else '正在通过桌面重新启动后台'}
        finally:
            self.restart_preparing = False

    async def sync_filter(self, *, authorize=False, force=False, enabled=None):
        import time
        manager = self.filter_install
        async with self.filter_lock:
            if enabled is not None:
                manager.set_enabled(enabled)
            if not isinstance(self.bridge, UxpBridge) or self.closing:
                return
            try:
                install_enabled = manager.enable_after_update()
            except (OSError, ValueError) as error:
                manager.state = {'phase': 'error', 'message': '无法读取或更新滤镜自动安装设置', 'detail': str(error)}
                return
            if not force and time.monotonic() < manager.next_check:
                return
            await asyncio.to_thread(manager.check, authorize=authorize, inspect_only=True)
            if not install_enabled:
                manager.next_check = time.monotonic() + 120
                if manager.state['phase'] in ('waiting', 'permission'):
                    manager.state = {'phase': 'disabled', 'message': ''}
                return
            if manager.state['phase'] == 'waiting' and not await asyncio.to_thread(self.uxp.running):
                try:
                    self.require_update_idle('安装诊断滤镜')
                    if self.closing or self.stability.active:
                        raise RuntimeError('后台正在处理其他操作')
                except RuntimeError:
                    if authorize:
                        raise
                    return
                # Filter files and Windows consent have their own lock. Keep
                # plugin maintenance exclusive without occupying the Caps lock.
                self.filter_installing = True
                try:
                    await asyncio.to_thread(manager.check, authorize)
                finally:
                    self.filter_installing = False
            manager.next_check = time.monotonic() + (10 if manager.state['phase'] == 'waiting' else 120)

    async def sync_canvas(self, *, authorize=False, force=False, enabled=None):
        import time
        manager = self.canvas_install
        async with self.canvas_lock:
            if enabled is not None:
                manager.set_enabled(enabled)
            if not isinstance(self.bridge, UxpBridge) or self.closing:
                return
            try:
                install_enabled = manager.enable_after_update()
            except (OSError, ValueError) as error:
                manager.state = {'phase': 'error', 'message': '无法读取或更新画布组件自动安装设置', 'detail': str(error)}
                return
            if not force and time.monotonic() < manager.next_check:
                return
            await asyncio.to_thread(manager.check, authorize=authorize, inspect_only=True)
            if not install_enabled:
                manager.next_check = time.monotonic() + 120
                if manager.state['phase'] in ('waiting', 'permission'):
                    manager.state = {'phase': 'disabled', 'message': ''}
                return
            if manager.state['phase'] in ('waiting', 'permission') and not await asyncio.to_thread(self.uxp.running):
                if manager.state['phase'] == 'permission' and not authorize:
                    manager.next_check = time.monotonic() + 120
                    return
                try:
                    self.require_update_idle('安装画布背景组件')
                    if self.closing or self.stability.active:
                        raise RuntimeError('后台正在处理其他操作')
                except RuntimeError:
                    if authorize:
                        raise
                    return
                # Generator installation uses its own lock and never blocks Caps operations.
                self.canvas_installing = True
                try:
                    await asyncio.to_thread(manager.check, authorize)
                finally:
                    self.canvas_installing = False
            manager.next_check = time.monotonic() + (10 if manager.state['phase'] == 'waiting' else 120)

    def _sync_running_photoshop_com(self, *, force=False):
        """Align Windows user default Photoshop.Application COM to the unique verified running PS."""
        if os.name != 'nt':
            return None
        import win32api
        import win32process
        from .uxp_management import photoshop_process_ids
        pids = photoshop_process_ids()
        if len(pids) != 1:
            return None
        pid = pids[0]
        if not force and getattr(self, '_auto_com_checked_pid', None) == pid:
            return None
        self._auto_com_checked_pid = pid
        handle = win32api.OpenProcess(0x410, False, pid)
        try:
            running_path = Path(win32process.GetModuleFileNameEx(handle, 0)).resolve(strict=True)
        finally:
            handle.Close()
        st = self.photoshop_com.status()
        current = st.get('default') or {}
        if current.get('path') and Path(current['path']).resolve() == running_path:
            return None
        saved = self.photoshop_com.saved()
        if saved and saved.get('pending'):
            return None
        match = next(
            (item for item in st.get('versions', [])
             if item.get('id') and item.get('path') and Path(item['path']).resolve() == running_path),
            None,
        )
        if not match:
            return None
        self.photoshop_com.switch(match['id'])
        logging.info('Auto-aligned Photoshop default COM to %s (%s)', match['id'], running_path)
        return match['name']

    async def auto_maintain(self, status):
        """Background self-healing: unlock orphaned UXP/COM locks and align running PS COM."""
        import time
        now = time.monotonic()
        if now - getattr(self, '_auto_maintain_at', 0.0) < 12.0:
            return
        self._auto_maintain_at = now
        if self.closing or self.updating or self.restart_preparing or self.extension_install_state.get('active'):
            return
        if not self.preferences.data.get('enabled', True):
            return
        # 1. Auto-reconcile & unlock orphaned/unverifiable UXP pending locks (never replay, always archive).
        if isinstance(self.bridge, UxpBridge):
            rec = status.get('photoshop', {}).get('uxp_recovery') or {}
            if rec.get('active') and not self.bridge.has_active_operation():
                try:
                    result = await self.bridge.reconcile_result()
                    if result.get('active') and (result.get('state') == 'invalid' or not result.get('session_current')):
                        await self.bridge.dismiss_pending()
                        logging.info('Auto-archived orphaned UXP pending lock')
                    self.status_wake.set()
                except Exception:
                    logging.debug('Auto UXP pending check skipped', exc_info=True)
        # 2. Auto-align Windows user COM default to the unique verified running Photoshop.
        if (not self.operation_lock.locked() and not self.bridge.busy and not self.photoshop_launcher.active
                and not (getattr(self, 'gradient_editor', None) and self.gradient_editor.phase != 'closed')):
            try:
                await asyncio.to_thread(self._sync_running_photoshop_com)
            except Exception:
                logging.debug('Auto COM alignment skipped', exc_info=True)

    async def force_recover(self):
        """One-click forced recovery: unlock orphaned UXP/COM state, align COM, reconnect hooks/IME, or restart backend."""
        steps = []
        # Step 1: Reconcile and unlock orphaned UXP pending state (archives evidence, never replays).
        if isinstance(self.bridge, UxpBridge):
            pending = getattr(getattr(self.bridge, 'transport', None), 'pending', None)
            if pending and (pending.value or pending.error):
                if self.bridge.has_active_operation():
                    raise RuntimeError('Photoshop 仍在执行原操作，请等待结束或手动取消后再恢复')
                result = await self.bridge.reconcile_result()
                if result.get('active') and (result.get('state') == 'invalid' or not result.get('session_current')):
                    await self.bridge.dismiss_pending()
                    steps.append('已归档并解锁旧任务锁定')
                elif not result.get('active'):
                    steps.append('已核对并释放原任务状态')
        # Step 2: Align default COM to running Photoshop if mismatched.
        if not self.operation_lock.locked() and not self.bridge.busy:
            try:
                aligned = await asyncio.to_thread(self._sync_running_photoshop_com, force=True)
                if aligned:
                    steps.append(f'已对齐 COM 默认版本（{aligned}）')
            except Exception:
                logging.debug('Force recovery COM sync skipped', exc_info=True)
        # Step 3: Reconnect shortcuts, IME & wake menu host; escalate to desktop restart if broken.
        need_restart = False
        desktop = self.desktop
        if desktop:
            diag = input_report(desktop)
            if (diag.get('integrity') or {}).get('mismatch') or not desktop.hwnd:
                need_restart = True
            else:
                try:
                    await self.extension_recovery.reconnect(self)
                    steps.append('已重连快捷键与输入法')
                except RuntimeError as err:
                    if self.extension_recovery.result in ('offline', 'failed', 'unknown'):
                        need_restart = True
                    else:
                        if steps:
                            await self.broadcast({'type': 'status', 'data': await self.dispatch('status', {})})
                            return {'message': '；'.join(steps) + f'（快捷键提示：{err}）'}
                        raise
        if need_restart:
            res = await self.restart_backend()
            steps.append(res.get('message', '正在重启后台'))
            return {'message': '；'.join(steps), 'restarting': True}
        self.health_audit_report = None
        await self.broadcast({'type': 'status', 'data': await self.dispatch('status', {})})
        return {'message': '；'.join(steps) if steps else '已完成强制恢复，状态正常'}

    async def install_all_extensions(self, photoshop_exe=None, *, force=False, close_photoshop=False, relaunch=True):
        """Install/repair UXP, Diagnostic Filter, and Canvas Generator in one flow with at most one UAC prompt."""
        import time
        from . import canvas_install as canvas_mod, filter_install as filter_mod
        from .elevated_install import authorize_batched_install, can_self_elevate
        from .photoshop_launch import request_close_photoshop
        from .photoshop_version import installed_paths
        from .settings import atomic_json

        if not isinstance(self.bridge, UxpBridge):
            raise RuntimeError('当前未启用 UXP 执行端')
        if self.extension_install_state.get('active'):
            raise RuntimeError('扩展组件正在安装中，请稍候')
        if self.stability.report.get('original_restore_pending') or self.stability.report.get('normal_quit', {}).get('phase') in ('submitted', 'unknown'):
            raise RuntimeError('原稿恢复或正常退出仍待核对，未修改扩展组件')
        self.require_update_idle('一键安装或修复扩展组件')

        uxp_st = await asyncio.to_thread(self.uxp.status)
        await asyncio.to_thread(self.filter_install.check, inspect_only=True)
        await asyncio.to_thread(self.canvas_install.check, inspect_only=True)

        need_uxp_install = force or (not uxp_st.get('installed') or not uxp_st.get('matches_builtin') or bool(uxp_st.get('error')))
        need_uxp_reg = (not need_uxp_install and bool((uxp_st.get('registration') or {}).get('needs_repair')))
        need_uxp_enable = force or not uxp_st.get('enabled')
        need_filter = (self.filter_install.inspection.get('installation') != 'unsupported') and (
            force or self.filter_install.inspection.get('installation') != 'installed'
        )
        need_canvas = (self.canvas_install.inspection.get('installation') != 'unsupported') and (
            force or self.canvas_install.inspection.get('installation') != 'installed'
        )

        if not any((need_uxp_install, need_uxp_reg, need_uxp_enable, need_filter, need_canvas)):
            self.health_audit_report = None
            await self.broadcast({'type': 'status', 'data': await self.dispatch('status', {})})
            return {'message': '全部扩展组件均已安装并核验一致', 'changed': False}

        was_running = await asyncio.to_thread(self.uxp.running)
        self.extension_install_state = {'active': True, 'phase': 'preparing', 'message': '正在准备安装全部插件…'}
        try:
            if was_running:
                if not close_photoshop:
                    raise RuntimeError('请先保存并正常关闭 Photoshop，再安装或修复全部插件')
                self.extension_install_state = {
                    'active': True,
                    'phase': 'closing-ps',
                    'message': '已请求关闭 Photoshop（如有未保存文档请在 PS 中保存或取消）…',
                }
                await self.broadcast({'type': 'status', 'data': await self.dispatch('status', {})})
                await asyncio.to_thread(request_close_photoshop)
                deadline = time.monotonic() + 45.0
                while time.monotonic() < deadline:
                    if not await asyncio.to_thread(self.uxp.running):
                        break
                    await asyncio.sleep(0.3)
                if await asyncio.to_thread(self.uxp.running):
                    raise RuntimeError('Photoshop 仍在运行（可能正在等待保存或已取消关闭），已取消本次安装')

            self.extension_install_state = {'active': True, 'phase': 'installing', 'message': '正在安装并核验全部插件组件…'}
            await self.broadcast({'type': 'status', 'data': await self.dispatch('status', {})})

            # Step A: UXP (user-profile write; short operation_lock, never held during UAC)
            if need_uxp_install or need_uxp_reg or need_uxp_enable:
                if self.filter_installing or self.canvas_installing or self.photoshop_launcher.active or self.operation_lock.locked() or self.bridge.busy:
                    raise RuntimeError('请等待当前操作结束后再安装扩展组件')
                async with self.operation_lock:
                    if need_uxp_install:
                        await asyncio.to_thread(self.uxp.install, None, photoshop_exe or None)
                    elif need_uxp_reg:
                        await asyncio.to_thread(self.uxp.repair_registration)
                    if need_uxp_enable:
                        await asyncio.to_thread(self.uxp.set_enabled, True)

            # Step B: Filter + Canvas under dedicated locks only (never acquire operation_lock during UAC)
            if need_filter or need_canvas:
                async with self.filter_lock:
                    async with self.canvas_lock:
                        if need_filter:
                            self.filter_installing = True
                        if need_canvas:
                            self.canvas_installing = True
                        try:
                            def _run_batched():
                                running = self.uxp.running
                                if running():
                                    raise RuntimeError('请先保存并正常关闭 Photoshop，再安装扩展组件')
                                paths = installed_paths()
                                elevated_batches = []
                                filter_ctx = None
                                canvas_ctx = None

                                if need_filter:
                                    f_folders = filter_mod.supported_folders(paths)
                                    if f_folders:
                                        f_mgr = self.filter_install
                                        if f_mgr.receiver.is_dir() and any(p.name not in filter_mod.RECEIVER for p in f_mgr.receiver.iterdir()):
                                            raise ValueError(f'滤镜接收端目录含有其他文件，已保留：{f_mgr.receiver}')
                                        f_native = filter_mod.native_plan(f_folders, force=force)
                                        f_receiver = filter_mod.changes(f_mgr.receiver, filter_mod.RECEIVER, filter_mod.BUNDLE / 'uxp', force=force)
                                        f_manifest = json.loads((filter_mod.BUNDLE / 'uxp/manifest.json').read_bytes())
                                        f_index = f_mgr.registration.status(f_manifest)
                                        if f_index['state'] in ('invalid', 'disabled'):
                                            raise ValueError(f_index['error'] or '滤镜接收端在 Photoshop 中已禁用')
                                        f_reg = f_mgr.registration.prepare(f_manifest)
                                        if f_native or f_receiver or f_reg[1] is not None:
                                            try:
                                                filter_mod.install(f_native + f_receiver, running, lambda: f_mgr.registration.commit(f_reg))
                                                f_mgr.consent_pending.unlink(missing_ok=True)
                                            except filter_mod.FilterWriteDenied as err:
                                                if Path(err.filename) not in {p for p, _, _ in f_native} or running():
                                                    raise
                                                elevated_batches.append(('filter', filter_mod.native_plan(f_folders, force=force)))
                                                filter_ctx = (f_folders, f_reg)

                                if need_canvas:
                                    c_folders = canvas_mod.supported_folders(paths)
                                    if c_folders:
                                        c_mgr = self.canvas_install
                                        c_plan = [item for folder in c_folders for item in canvas_mod.changes(folder, c_mgr.runtime, c_mgr.source, force=force)]
                                        if c_plan:
                                            try:
                                                canvas_mod.install(c_plan, running)
                                                c_mgr.consent_pending.unlink(missing_ok=True)
                                            except canvas_mod.CanvasWriteDenied:
                                                if running():
                                                    raise
                                                elevated_batches.append(('canvas', c_plan))
                                                canvas_ctx = c_folders

                                if elevated_batches:
                                    kinds = {k for k, _ in elevated_batches}
                                    if 'filter' in kinds:
                                        atomic_json(self.filter_install.consent_pending, {'pending': True})
                                        self.filter_install.state = {'phase': 'authorizing', 'message': '请在 Windows 授权窗口（151500px-menu）确认安装'}
                                    if 'canvas' in kinds:
                                        atomic_json(self.canvas_install.consent_pending, {'pending': True})
                                        self.canvas_install.state = {'phase': 'authorizing', 'message': '请在 Windows 授权窗口（151500px-menu）确认安装'}
                                    try:
                                        if can_self_elevate():
                                            authorize_batched_install(elevated_batches, running, runtime=self.runtime)
                                        else:
                                            for kind, batch_plan in elevated_batches:
                                                if kind == 'filter':
                                                    filter_mod.authorize_machine_install(batch_plan, running)
                                                else:
                                                    canvas_mod.authorize_machine_install(batch_plan, running)
                                    except Exception as cause:
                                        if 'filter' in kinds:
                                            self.filter_install.state = {'phase': 'permission', 'message': '未完成管理员授权，可重新点击「强制安装 / 修复全部插件」', 'detail': str(cause)}
                                        if 'canvas' in kinds:
                                            self.canvas_install.state = {'phase': 'permission', 'message': '未完成管理员授权，可重新点击「强制安装 / 修复全部插件」', 'detail': str(cause)}
                                        raise RuntimeError(f'未完成管理员授权：{cause}') from cause

                                    if filter_ctx is not None:
                                        f_folders, f_reg = filter_ctx
                                        if filter_mod.native_plan(f_folders):
                                            raise RuntimeError('授权后滤镜文件校验未通过')
                                        f_receiver = filter_mod.changes(self.filter_install.receiver, filter_mod.RECEIVER, filter_mod.BUNDLE / 'uxp', force=force)
                                        filter_mod.install(f_receiver, running, lambda: self.filter_install.registration.commit(f_reg))
                                        self.filter_install.consent_pending.unlink(missing_ok=True)
                                    if canvas_ctx is not None:
                                        self.canvas_install.consent_pending.unlink(missing_ok=True)

                                self.filter_install.check(inspect_only=True)
                                self.canvas_install.check(inspect_only=True)
                                self.filter_install.next_check = time.monotonic() + 120
                                self.canvas_install.next_check = time.monotonic() + 120

                            await asyncio.to_thread(_run_batched)
                        finally:
                            self.filter_installing = False
                            self.canvas_installing = False

            relaunched = False
            if was_running and close_photoshop and relaunch:
                self.extension_install_state = {'active': True, 'phase': 'relaunching-ps', 'message': '全部插件已安装完成，正在重新启动 Photoshop…'}
                await self.broadcast({'type': 'status', 'data': await self.dispatch('status', {})})
                try:
                    async with self.operation_lock:
                        uxp_now = await asyncio.to_thread(self.uxp.status)
                        await self.photoshop_launcher.start(
                            uxp_now['installed'] and uxp_now['enabled'] and not uxp_now['error'], focus_existing=True)
                    relaunched = True
                except Exception as err:
                    logging.warning('Auto-relaunch Photoshop after extension install failed: %s', err)

            self.health_audit_report = None
            msg = '全部插件已安装并核验一致，正在重新启动 Photoshop' if relaunched else '全部插件已安装并核验一致'
            return {'message': msg, 'changed': True, 'relaunched': relaunched}
        finally:
            self.extension_install_state = {'active': False, 'phase': 'idle', 'message': ''}
            await self.broadcast({'type': 'status', 'data': await self.dispatch('status', {})})

    async def sync_uxp_auto(self, force=False):
        import time
        if not isinstance(self.bridge,UxpBridge):return
        if not force and time.monotonic()-self.uxp_auto.checked<15:return
        self.uxp_auto.checked=time.monotonic()
        if self.operation_lock.locked() or self.updating or self.closing:return
        if not self.uxp_auto.enabled:
            self.uxp_auto.phase='disabled';return
        # Read-only discovery does not occupy the interactive operation lock.
        current=await asyncio.to_thread(self.uxp.status)
        action=self.uxp_auto.plan(current)
        if action is None:return
        pending=getattr(getattr(self.bridge,'transport',None),'pending',None)
        blocked=bool(self.bridge.busy or getattr(self.bridge,'_queue',[]) or self.photoshop_launcher.active or
                     pending and (pending.value or pending.error) or self.desktop and self.desktop.visible or
                     self.stability.active or self.stability.report.get('original_restore_pending') or
                     self.stability.report.get('normal_quit',{}).get('phase') in ('submitted','unknown'))
        if blocked or await asyncio.to_thread(self.uxp.running):
            self.uxp_auto.wait(action,blocked)
            return
        if self.operation_lock.locked() or self.updating or self.closing or self.filter_installing:return
        async with self.operation_lock:
            await asyncio.to_thread(self.uxp_auto.step,self.uxp,blocked)

    async def photoshop_start_ready(self, started_at_ms):
        if not isinstance(self.bridge,UxpBridge):return True
        try:
            folder=await asyncio.to_thread(lambda:self.bridge.transport.folder)
            from .uxp_bridge import read_heartbeat
            heartbeat=await asyncio.to_thread(read_heartbeat,folder)
            return heartbeat.get('phase')=='ready' and int(heartbeat['session'].split('-')[0])>=started_at_ms
        except (OSError,ValueError,RuntimeError,KeyError):return False

    async def _restore_canvas_shape(self,epoch):
        # Caller owns operation_lock. Take the token once. A late close must
        # never restore over a newer panel or retry an uncertain request.
        source=getattr(self,'canvas_shape_source',None)
        if not source or source[0]!=epoch:return
        self.canvas_shape_source=None
        self.desktop.canvas_shape_epoch=None
        _,name,stamp,prepared=source
        if prepared is not None:
            await self.bridge.execute(name,frozen_target=prepared,style_source=stamp,cancel_tool=True)

    async def cancel_canvas_shape(self,epoch):
        async with self.operation_lock:
            await self._restore_canvas_shape(epoch)

    async def read_canvas_shape(self,args):
        from .commands import SHAPE_TOOLS, shape_tool_style
        epoch=args['menu_epoch']
        name=args['params']['tool']
        if name not in SHAPE_TOOLS or not isinstance(self.bridge,UxpBridge):return
        reply={'type':'canvas.shape.style','epoch':epoch,'tool':name}
        try:
            self.require_uxp_enabled()
            if self.operation_lock.locked() or self.bridge.busy or self.photoshop_launcher.active:
                raise TaskCancelled('Photoshop 正忙')
            async def check(target):
                async with self.panel_lock:
                    if not self.desktop.visible or epoch!=self.desktop.menu_epoch:raise TaskCancelled('画布菜单已关闭')
                    await asyncio.to_thread(self.desktop.require_action_focus)
                    await asyncio.to_thread(self.desktop.require_menu_layer_target,name,target)
            async with self.operation_lock:
                await asyncio.to_thread(self.desktop.require_action_focus)
                prior=getattr(self,'canvas_shape_source',None)
                if prior:await self._restore_canvas_shape(prior[0])
                from .layer_context import empty_canvas_target
                empty=empty_canvas_target(getattr(self.desktop,'menu_layer_context',None))
                result=await self.bridge.execute(name,before_dispatch=check,inspect_tool=True,prepare_tool=True,
                                                 **({'frozen_target':empty} if empty else {}))
                values=json.loads(result['result'])
                prepared=result['target'] if values.get('prepared') is True else None
                self.canvas_shape_source=(epoch,name,values['style_source'],prepared)
                self.desktop.canvas_shape_epoch=epoch
                try:
                    await check(result['target'])
                    reply['style']=shape_tool_style(values['tool_style'])
                except Exception:
                    await self._restore_canvas_shape(epoch)
                    raise
        except Exception:
            reply.pop('style',None)
            logging.exception('Failed to read Photoshop canvas shape defaults')
        if self.desktop.visible and self.desktop.menu_epoch==epoch:
            self.desktop._send_menu_event(reply)

    async def style_preflight(self, event):
        # Only a definitive pre-write refusal can take the old path. Group
        # paste must keep its exact selection and validate all descendants.
        from .operation_target import validate_target
        desktop=self.desktop
        owner=event['owner']
        try:
            if (self.closing or self.updating or desktop.visible or
                    await asyncio.to_thread(desktop.clipboard_workspace)!=owner):
                return
            selecting=event.get('type')=='layer.direct'
            command=event.get('command') if selecting else 'pasteStyle'
            if selecting and command not in ('selectAbove','selectBelow','extendAbove','extendBelow'):return
            binding=desktop.native_style.selection if selecting else desktop.native_style.binding
            if not binding or binding[1]['grant']!=event.get('grant'):
                return
            if event['outcome']=='unavailable':
                if selecting:
                    await self.dispatch('action.execute',{'name':command},clipboard_context=(owner,None))
                    return
                desktop.native_style.revoke()
                await self.clipboard_action('pasteStyle',{})
                return
            if event['outcome']!='legacy':return
            target={**validate_target(event),'session':event['session']}
            result=await self.dispatch('action.execute',{'name':command},clipboard_context=(owner,target))
            if selecting:return
            message=result.get('message') if result.get('cancelled') else '已粘贴图层样式'
        except Exception as error:
            logging.warning('Native style preflight stopped: %s',error)
            message=str(error)
        if desktop.target==owner:
            await asyncio.to_thread(desktop.clipboard_feedback,owner,message)

    async def clipboard_action(self, name, args):
        if not self.desktop:return
        import time
        from .operation_target import validate_target
        started=time.perf_counter()
        desktop=self.desktop
        choice=None
        native_style=getattr(desktop,"native_style",None)
        chooser_handed_back=False
        async with self.panel_lock:
            scope_epoch=desktop.menu_epoch
            epoch=args.get('menu_epoch',scope_epoch if desktop.visible else None)
            if epoch is not None and (epoch!=scope_epoch or not desktop.visible):return
            owner=await asyncio.to_thread(desktop.clipboard_workspace)
            if name=='clipboard.choice':
                choice=getattr(self,'_clipboard_choice',None)
                command=args.get('params',{}).get('command')
                if not (desktop.visible and choice and choice['owner']==owner and
                        choice['epoch']==epoch and command in choice['commands']):
                    return
                self._clipboard_choice=None

        def require_scope(require_visible=True):
            if desktop.menu_epoch!=scope_epoch or require_visible and epoch is not None and not desktop.visible:
                raise TaskCancelled('菜单已重新打开，已取消旧剪贴板操作')
            try:current_owner=desktop.clipboard_workspace()
            except RuntimeError as error:raise TaskCancelled(str(error)) from error
            if current_owner!=owner or desktop.menu_epoch!=scope_epoch:
                raise TaskCancelled('剪贴板目标工作区已改变')

        def require_publication():
            if getattr(self,'closing',False):raise TaskCancelled('服务正在退出，未提交剪贴板操作')
            if getattr(self,'_dialog_tasks',None):raise TaskCancelled('请先关闭图层样式窗口')
            if getattr(getattr(self,'photoshop_launcher',None),'active',False):
                raise TaskCancelled('Photoshop 正在启动或结果待确认，未提交剪贴板操作')
            self.require_uxp_enabled()
            require_scope(not chooser_handed_back)

        def hand_back_chooser():
            require_publication()
            desktop.hide_if_epoch(epoch)
            if desktop.visible or desktop.menu_epoch!=epoch:
                raise TaskCancelled('剪贴板圆环已改变，未提交复制')

        async def before_paste(_):
            async with self.panel_lock:
                await asyncio.to_thread(require_publication)

        async def finish(message, close=False, layer_context=None, after_legacy=False):
            async with self.panel_lock:
                try:await asyncio.to_thread(require_scope,not (after_legacy or chooser_handed_back))
                except TaskCancelled:return
                if layer_context is not None:desktop.layer_context=layer_context
                if epoch is not None and not chooser_handed_back:
                    if close:await asyncio.to_thread(desktop.hide_if_epoch,epoch)
                    elif desktop.hold_active:
                        await asyncio.to_thread(desktop.hide_if_epoch,epoch,restore=False)
                await asyncio.to_thread(desktop.clipboard_feedback,owner,message)

        # A quick D+C or C+D can arrive while Photoshop is still reading
        # the first key. Only that read can supply the second key's target.
        primary=None
        paired=None
        try:
            details=None
            target=None
            layer_context=None
            if choice:
                target=choice['target']
                token=choice.get('cache_token')
                if token:
                    self.require_uxp_enabled()
                    if self.operation_lock.locked() or self.bridge.busy:
                        raise RuntimeError('操作进行中，请完成后再使用剪贴板')
                    async with self.operation_lock:
                        # The consumed ring no longer needs to own Photoshop's
                        # foreground while UXP reads the cached choice.
                        async with self.panel_lock:
                            await asyncio.to_thread(hand_back_chooser)
                            chooser_handed_back=True
                        if native_style:native_style.revoke()
                        details=await asyncio.to_thread(self.bridge.copy_clipboard,target['session'],
                            {'cache_token':token,'command':command,'target':target},require_publication)
                        if native_style:native_style.copied(owner,details,target['session'])
            else:
                pending=getattr(self,'_clipboard_primary',None)
                if name in ('copyShapeFill','copyStyle') and pending is None and not self.operation_lock.locked():
                    primary=asyncio.get_running_loop().create_future()
                    self._clipboard_primary=(owner,scope_epoch,primary)
                elif name=='copyFillStyle' and pending:
                    if pending[:2]!=(owner,scope_epoch):
                        raise TaskCancelled('剪贴板目标工作区已改变')
                    paired=await asyncio.shield(pending[2])
                    if not paired:
                        raise TaskCancelled('首次复制未核验，未合并图层效果')
                    await asyncio.to_thread(require_publication)
                installed,session=await asyncio.to_thread(self.bridge.clipboard_protocol) if isinstance(self.bridge,UxpBridge) else ((0,0,0),None)
                if paired and (installed<DIRECT_CLIPBOARD_VERSION or session!=paired['target']['session']):
                    raise TaskCancelled('剪贴板会话已改变，未合并图层效果')
                if installed<(0,3,147):
                    command={'copyShapeFill':'shape.copyFill','copyFillStyle':'shape.copyFillStyle'}.get(name,name)
                else:
                    self.require_uxp_enabled()
                    if self.operation_lock.locked() or self.bridge.busy:
                        raise RuntimeError('操作进行中，请完成后再使用剪贴板')
                    direct_copy={'copyShapeFill':'shape.copyFill','copyStyle':'copyStyle','copyFillStyle':'shape.copyFillStyle'}
                    copying=name in direct_copy
                    inspect_started=time.perf_counter()
                    async with self.operation_lock:
                        await asyncio.to_thread(require_publication)
                        if native_style and copying:native_style.revoke()
                        if installed>=DIRECT_CLIPBOARD_VERSION and copying:
                            if not isinstance(session,str) or not session:raise TaskCancelled('剪贴板会话不可用')
                            details=await asyncio.to_thread(self.bridge.copy_clipboard,session,
                                paired or {'direct':direct_copy[name]},before_publish=require_publication,action_name=name)
                        elif installed>=SMART_CLIPBOARD_VERSION:
                            if not isinstance(session,str) or not session:raise TaskCancelled('剪贴板会话不可用')
                            if copying:
                                if name!='copyStyle':
                                    raise RuntimeError('请重启 Photoshop 加载新版 UXP 插件以使用直出复制快捷键')
                                details=await asyncio.to_thread(self.bridge.copy_clipboard,session,before_publish=require_publication)
                            else:
                                outcome=await self.bridge.paste_clipboard(session,before_paste,require_publication)
                                details=json.loads(outcome['result'])
                                details['target']=outcome['target']
                                if details.get('executed') and not details.get('cancelled'):
                                    layer_context=dict(self.bridge.layer_context)
                        else:
                            if name in ('copyShapeFill','copyFillStyle'):
                                command=direct_copy[name]
                            else:
                                response=await asyncio.to_thread(self.bridge.transport.call,'inspect',
                                    clipboard_options='copy' if copying else 'paste')
                                details=response['clipboard_options']
                        if native_style and copying:native_style.copied(owner,details,session)
                    logging.info('Clipboard %s options completed in %.1fms',name,(time.perf_counter()-inspect_started)*1000)

            if details is not None and not details.get('executed'):
                commands=list(dict.fromkeys(command for command in details['commands'] if command in CLIPBOARD_ACTIONS[name]))
                if not commands:
                    empty_messages={
                        'copyShapeFill':'请单选文字、形状或填充图层',
                        'copyStyle':'当前图层没有可复制的图层样式',
                        'copyFillStyle':'请单选带图层效果的文字、形状或填充图层',
                    }
                    await finish(empty_messages.get(name,'当前没有可复制的外观或样式') if copying else
                                 '当前图层不支持最近复制的内容，或图层已锁定')
                    return
                source=details['target']
                target={**validate_target(source),'session':source['session']}
                if len(commands)>1:
                    async with self.panel_lock:
                        await asyncio.to_thread(require_scope)
                        chooser_epoch=await asyncio.to_thread(desktop.clipboard_chooser,owner,epoch)
                        self._clipboard_choice={'owner':owner,'epoch':chooser_epoch,'target':target,'commands':commands,
                            **({'cache_token':details['cache_token']} if copying and 'cache_token' in details else {})}
                        desktop._send_menu_event({'type':'clipboard.chooser','epoch':chooser_epoch,'copying':copying,'commands':commands})
                    logging.info('Clipboard %s chooser sent in %.1fms',name,(time.perf_counter()-started)*1000)
                    return
                command=commands[0]
                if command=='pasteStyle' and len(target['layer_ids'])>128:
                    target=None

            messages={'shape.copyPaint':'已复制形状外观','copyStyle':'已复制图层样式',
                      'shape.pastePaint':'已粘贴形状外观','pasteStyle':'已粘贴图层样式'}
            if details is not None and details.get('executed'):
                command=details['command']
                cancelled=details.get('cancelled') is True
                if not cancelled and hasattr(desktop,'note_clipboard_command'):
                    desktop.note_clipboard_command('text.format' if details.get('text_format') is True else command)
                message='已取消剪贴板操作' if cancelled else (
                    '已'+PAINT_CLIPBOARD[command]['label'] if command in PAINT_CLIPBOARD else messages[command])
                if not cancelled and details.get('text_format') is True:
                    label='文字样式和图层效果' if details.get('text_effects') is True else '文字样式'
                    message=f'已复制{label}' if copying else f"已粘贴{label}到 {details['count']} 个图层"
                await finish(message,close=not cancelled or choice is not None,
                             layer_context=layer_context)
            else:
                await asyncio.to_thread(require_scope)
                result=await self.dispatch('action.execute',{'name':command,**({'menu_epoch':epoch} if epoch is not None else {})},
                                           clipboard_context=(owner,target) if target else None)
                if not result.get('cancelled') and hasattr(desktop,'note_clipboard_command'):
                    desktop.note_clipboard_command(command)
                message=result['message'] if result.get('cancelled') else (
                    '已'+PAINT_CLIPBOARD[command]['label'] if command in PAINT_CLIPBOARD else messages[command])
                await finish(message,after_legacy=True)
            logging.info('Clipboard %s result delivered in %.1fms',command,(time.perf_counter()-started)*1000)
            if primary and details and details.get('executed') and details.get('verified') and not details.get('cancelled'):
                token=details.get('pair_token')
                if isinstance(token,str) and token.startswith(session+':clipboard:') and len(token)<=128:
                    paired={'command':'shape.copyFillStyle','target':details['target'],'cache_token':token}
        except TaskCancelled as error:
            await finish(str(error),close=choice is not None)
        except Exception as error:
            await finish(str(error),close=choice is not None)
            raise
        finally:
            if primary:
                self._clipboard_primary=None
                primary.set_result(paired)

    def schedule_restore_tab_chrome(self, reason='auto', delay=0.22):
        if (self.closing or self.updating or self.stability.active or self.photoshop_launcher.active
                or not self.preferences.data.get('enabled', True)
                or not self.preferences.data.get('auto_restore_tab_chrome', True)
                or (self.preferences.data.get('shortcuts') or {}).get('toggle') != 'tab'
                or not isinstance(self.bridge, UxpBridge)):
            return
        previous = getattr(self, '_tab_chrome_task', None)
        if previous and not previous.done():
            # An inspect request for chrome can already be executing a menu
            # command in PS. Never cancel its waiter and submit another copy.
            return
        if not self.desktop:
            return
        origin = self.desktop.gui.GetForegroundWindow()
        if not origin or not self.desktop._is_photoshop(origin):
            return
        def session():
            hint = getattr(self.bridge, '_clipboard_protocol_hint', None)
            return hint[2] if hint else None
        original_session = session()
        async def _run():
            try:
                if delay > 0:
                    await asyncio.sleep(delay)
                # Wait for local contention only. Never replay a published command
                # or apply the previous window's request to another PS session.
                loop = asyncio.get_running_loop()
                deadline = loop.time() + 30
                while loop.time() < deadline:
                    if (not self.desktop or self.desktop.gui.GetForegroundWindow() != origin
                            or (original_session and session() != original_session)):
                        return
                    result=await self.restore_tab_chrome(reason=reason, manual=False)
                    if result.get('skipped')!='busy':return
                    await asyncio.sleep(.15)
                logging.info('Auto restore Options/Tools skipped (%s): Photoshop busy',reason)
            except asyncio.CancelledError:
                return
            except Exception as error:
                logging.info('Auto restore Options/Tools skipped (%s): %s', reason, error)
        self._tab_chrome_task = asyncio.create_task(_run())

    async def restore_tab_chrome(self, *, reason='manual', manual=True):
        if not isinstance(self.bridge, UxpBridge):
            if manual:
                raise RuntimeError('勾选选项/工具栏需要 UXP 插件')
            return {'checked': False, 'skipped': 'no-uxp'}
        if not manual:
            if (self.closing or self.updating or self.stability.active or self.photoshop_launcher.active
                    or not self.preferences.data.get('enabled', True)
                    or not self.preferences.data.get('auto_restore_tab_chrome', True)
                    or (self.preferences.data.get('shortcuts') or {}).get('toggle') != 'tab'):
                return {'checked': False, 'skipped': 'disabled'}
            if not self.desktop or not self.desktop._is_photoshop(self.desktop.gui.GetForegroundWindow()):
                return {'checked': False, 'skipped': 'outside'}
            if self.operation_lock.locked() or self.bridge.busy or getattr(self.bridge, '_queue', []):
                return {'checked': False, 'skipped': 'busy'}
        elif self.operation_lock.locked() or self.bridge.busy or getattr(self.bridge, '_queue', []):
            raise RuntimeError('请等待当前 Photoshop 操作完成后再勾选选项/工具栏')
        async with self.operation_lock:
            result = await self.bridge.restore_tab_chrome()
        if not (result.get('options_checked') is True and result.get('tools_checked') is True):
            missing = '、'.join(label for key,label in (('options_checked','选项'),('tools_checked','工具'))
                                if result.get(key) is not True)
            raise RuntimeError(f'Photoshop 未确认「{missing}」已打开，请在「窗口」菜单中核对')
        restored = result.get('restored') or []
        if restored:
            labels = {'options': '选项', 'tools': '工具'}
            joined = '、'.join(f'「{labels.get(k, k)}」' for k in restored)
            message = f'已重新勾选 {joined}'
            logging.info('Restored Photoshop chrome panels (%s): %s', reason, restored)
        else:
            message = '「选项」和「工具」已处于勾选状态'
        return {'message': message, 'tab_chrome': result}

    async def dispatch(self, action, args, *, clipboard_context=None):
        if action in ('panel.open','panel.context','panel.toggle','panel.hold_begin','panel.recover_tab','menu.tools.open',
                      'layers.focus','action.execute','document.new','text.replace','text.split','stability.start'):
            move=getattr(self,'layer_move',None)
            if move:move.before_action(args.get('name') if action=='action.execute' else action)
        if getattr(self,'closing',False) is True and action not in ('status','tasks.list','tasks.get','logs.read','application.update.status'):
            raise RuntimeError('服务正在退出，本次操作未接受')
        if getattr(self,'updating',False) is True and action not in ('status','tasks.list','tasks.get','logs.read','application.update.status'):
            raise RuntimeError('应用正在更新，本次操作未接受')
        if action in ('menu.tools.open','menu.tools.request','menu.tools.preview','menu.tools.preferences'):
            from .menu_tools import MenuTools
            if not getattr(self,'menu_tools',None):self.menu_tools=MenuTools(self)
            return await getattr(self.menu_tools,action.rsplit('.',1)[1])(args)
        if action in ('layers.search','layers.focus'):
            from .layer_search import LayerSearch
            if not getattr(self,'layer_search',None):self.layer_search=LayerSearch(self)
            return await getattr(self.layer_search,'search' if action=='layers.search' else 'focus')(args)
        if action in ('text.read','text.replace','text.split'):
            from .text_tools import TextTools
            if not getattr(self,'text_tools',None):self.text_tools=TextTools(self)
            return await getattr(self.text_tools,action.split('.')[1])(args)
        if action=='stability.start':return await self.stability.start(args.get('profile','standard'))
        if action=='stability.stop':return self.stability.stop()
        if action=='stability.cleanup':return await self.stability.cleanup()
        if action=='stability.status':return self.stability.snapshot()
        if action=='stability.export':return self.stability.export()
        if getattr(getattr(self,'stability',None),'active',False) and action in ('diagnostics.start','panel.inspect','panel.calibrate','settings.save'):
            raise RuntimeError('稳定性测试进行中，请先停止后续测试')
        if action=='diagnostics.start':
            desktop=self.desktop
            scope=args.get('scope','all')
            def diagnostic_progress(snapshot):
                if desktop and scope in ('all','menu'):desktop.event({'type':'diagnostic.progress',**snapshot,'trigger':desktop.settings['shortcuts']['toggle'],'language':read_language(self.runtime)})
                asyncio.create_task(self.broadcast({'type':'diagnostics','data':snapshot}))
            self.diagnostics.listener=diagnostic_progress
            self.diagnostics.runtime_provider=lambda:{'application':service_identity(),
                'photoshop':self.bridge._status_snapshot(),'tasks':self.tasks.snapshot(),
                'application_update':self.application_updates.snapshot(),
                'graphics':getattr(self.desktop,'graphics',{}) if self.desktop else {},
                'menu_context_delivery':getattr(self.desktop,'menu_context_delivery',{}) if self.desktop else {}}
            self.diagnostics.input_provider=lambda:input_report(self.desktop)
            result=self.diagnostics.start(scope)
            if desktop and scope in ('all','menu'):
                from collections import deque
                desktop.trigger_events=deque(maxlen=64);desktop.diagnostic_trace=True;desktop._native_config()
                desktop.hotkey_events.clear()
                self.diagnostics.provider=lambda:{'events':list(desktop.trigger_events),'activation':getattr(desktop,'activation_snapshot',None),'configured_trigger':desktop.settings['shortcuts']['toggle'],'enabled':desktop.settings['enabled']}
                def finish_trace(_):
                    desktop.diagnostic_trace=False;desktop._native_config()
                self.diagnostics.task.add_done_callback(finish_trace)
            return result
        if action=='version.health.export':return await self.version_health.export()
        if action=='version.health.acknowledge':
            result=await self.version_health.acknowledge()
            await self.broadcast({'type':'version-health','data':result})
            return result
        if action=='diagnostics.status':return self.diagnostics.snapshot()
        if action=='diagnostics.export':return self.diagnostics.export()
        if action=='recovery.configure':
            result=self.extension_recovery.configure(args)
            self.status_wake.set()
            return result
        if action=='recovery.reconnect':
            return await self.extension_recovery.reconnect(self)
        if action=='recovery.force':
            return await self.force_recover()
        if action=='health.audit':
            from .health_audit import run_health_audit
            report = await run_health_audit(self, run_selftest=True)
            self.health_audit_report = report
            await self.broadcast({'type':'status','data':await self.dispatch('status',{})})
            return {**report, 'message': report['summary']}
        if action=='health.audit.export':
            from .health_audit import run_health_audit
            report = self.health_audit_report or await run_health_audit(self, run_selftest=True)
            self.health_audit_report = report
            return report
        if action=='extensions.install_all':
            return await self.install_all_extensions(
                args.get('photoshop_exe'),
                force=bool(args.get('force', False)),
                close_photoshop=bool(args.get('close_photoshop', False)),
                relaunch=bool(args.get('relaunch', True)),
            )
        if action in ('filter.auto', 'filter.authorize'):
            if action == 'filter.auto' and type(args.get('enabled')) is not bool:
                raise ValueError('滤镜自动安装选项无效')
            await self.sync_filter(authorize=action == 'filter.authorize', force=True,
                                   enabled=args.get('enabled') if action == 'filter.auto' else None)
            await self.broadcast({'type':'status','data':await self.dispatch('status',{})})
            return self.filter_install.state
        if action in ('canvas.auto', 'canvas.authorize'):
            if action == 'canvas.auto' and type(args.get('enabled')) is not bool:
                raise ValueError('画布组件自动安装选项无效')
            await self.sync_canvas(authorize=action == 'canvas.authorize', force=True,
                                   enabled=args.get('enabled') if action == 'canvas.auto' else None)
            await self.broadcast({'type':'status','data':await self.dispatch('status',{})})
            return self.canvas_install.state
        if action=='uxp.auto':
            self.uxp_auto.set_enabled(args.get('enabled'))
            if self.uxp_auto.enabled:await self.sync_uxp_auto(force=True)
            await self.broadcast({'type':'status','data':await self.dispatch('status',{})})
            return self.uxp_auto.snapshot()
        if action=='application.update.status':return self.application_updates.snapshot()
        if action=='application.update.auto':return self.application_updates.set_auto(args.get('enabled'))
        if action in ('application.update.check','application.update.download'):
            return self.application_updates.start(action.rsplit('.',1)[1])
        if action=='application.update.install':
            self.require_update_idle()
            async with self.operation_lock:
                self.updating=True
                reopen_control=bool(self.control.process and self.control.process.poll() is None)
                try:
                    result=await self.application_updates.prepare_install(
                        self.port,self.headless,self.no_desktop,open_control=reopen_control)
                except Exception:
                    self.updating=False
                    raise
                asyncio.get_running_loop().call_later(.5,self.stop_event.set)
                return result
        if action=='language.set':
            save_language(self.runtime,args.get('language'))
            await self.broadcast({'type':'status','data':await self.dispatch('status',{})})
            return {'message':'界面语言已保存；PS 插件名称需关闭 PS 后应用','language':read_language(self.runtime)}
        if isinstance(self.bridge,UxpBridge) and action in ('plugin.install','plugin.rollback','plugin.uninstall'):
            raise ValueError('当前使用 UXP 执行端，旧 JSX 脚本包不能替换菜单操作')
        if action == "commands.list":
            return {"commands": Application.execution_contracts(self)}
        if action == 'tasks.list':
            return self.tasks.snapshot()
        if action == 'tasks.get':
            return self.tasks.get(args.get('id'))
        if action == 'tasks.cancel':
            return self.bridge.request_cancel(args.get('id'))
        if action == 'tasks.reconcile':
            if not isinstance(self.bridge,UxpBridge):raise ValueError('结果核对仅适用于 UXP 任务')
            result=await self.bridge.reconcile_result()
            await self.broadcast({'type':'status','data':await self.dispatch('status',{})})
            return {**result,'message':result.get('message','没有待核对的 UXP 任务')}
        if action == 'tasks.reconcile.dismiss':
            if not isinstance(self.bridge,UxpBridge):raise ValueError('结果核对仅适用于 UXP 任务')
            result=await self.bridge.dismiss_pending()
            await self.broadcast({'type':'status','data':await self.dispatch('status',{})})
            return result
        if action=='photoshop.start':
            if self.operation_lock.locked() or self.bridge.busy or getattr(self.bridge,'_queue',[]):
                raise RuntimeError('请等待当前操作结束；启动请求未排队')
            async with self.operation_lock:
                opened = await self.photoshop_launcher.activate_running()
            if opened is not None:
                return opened
            if self.filter_installing:
                raise RuntimeError('请先完成或取消滤镜安装，再启动 Photoshop')
            await self.sync_uxp_auto(force=True)
            await self.sync_filter(force=True)
            if self.operation_lock.locked() or self.bridge.busy or getattr(self.bridge,'_queue',[]):
                raise RuntimeError('请等待当前操作结束；启动请求未排队')
            async with self.operation_lock:
                uxp=await asyncio.to_thread(self.uxp.status)
                return await self.photoshop_launcher.start(
                    uxp['installed'] and uxp['enabled'] and not uxp['error'], focus_existing=True)
        if action=='photoshop.com.status':
            return await asyncio.to_thread(self.photoshop_com.status)
        if action in ('photoshop.com.switch','photoshop.com.restore'):
            self.require_update_idle('更改 Photoshop COM 默认版本')
            editor=getattr(self,'gradient_editor',None)
            if editor and editor.phase!='closed':
                raise RuntimeError('请先关闭渐变编辑器，再更改 Photoshop COM 默认版本')
            async with self.operation_lock:
                if action=='photoshop.com.switch':
                    return await asyncio.to_thread(self.photoshop_com.switch,args.get('id'))
                return await asyncio.to_thread(self.photoshop_com.restore)
        if action=='uxp.status':return await asyncio.to_thread(self.uxp.status)
        if action in ('uxp.install','uxp.enable','uxp.disable','uxp.uninstall','uxp.rollback','uxp.apply-language','uxp.repair-registration'):
            if self.stability.report.get('original_restore_pending') or self.stability.report.get('normal_quit',{}).get('phase') in ('submitted','unknown'):
                raise RuntimeError('原稿恢复或正常退出仍待核对；未修改UXP插件')
            if self.filter_installing or self.photoshop_launcher.active or self.operation_lock.locked() or self.bridge.busy or getattr(self.bridge,'_queue',[]):
                raise RuntimeError('请等待图层操作结束后再管理 UXP 插件；本次请求未排队')
            async with self.operation_lock:
                if action=='uxp.install':result=await asyncio.to_thread(self.uxp.install,args.get('token'),args.get('photoshop_exe') or None)
                elif action in ('uxp.enable','uxp.disable'):result=await asyncio.to_thread(self.uxp.set_enabled,action=='uxp.enable')
                elif action=='uxp.apply-language':result=await asyncio.to_thread(self.uxp.apply_language)
                elif action=='uxp.repair-registration':result=await asyncio.to_thread(self.uxp.repair_registration)
                else:result=await asyncio.to_thread(getattr(self.uxp,action.split('.')[1]))
            if action in ('uxp.rollback','uxp.uninstall'):self.uxp_auto.set_enabled(False)
            self.status_wake.set()
            await self.broadcast({'type':'status','data':await self.dispatch('status',{})})
            return result
        if action == "status":
            import time as _time
            async def _input_service_cached():
                now = _time.monotonic()
                cached = getattr(self, '_input_service_cache', None)
                if cached and now - cached[0] < 5.0:
                    return cached[1]
                val = await asyncio.to_thread(input_service.status)
                self._input_service_cache = (now, val)
                return val
            status_coro = self.bridge.status(force=True) if args.get('refresh') and isinstance(self.bridge,PhotoshopBridge) else self.bridge.status()
            status, uxp, input_svc = await asyncio.gather(
                status_coro,
                asyncio.to_thread(self.uxp.status),
                _input_service_cached(),
            )
            recent, label_colors = await asyncio.gather(
                asyncio.to_thread(self.recent_documents.refresh, status.get('photoshop_version')),
                asyncio.to_thread(self.label_palette.available, status),
            )
            if isinstance(self.bridge,UxpBridge) and not uxp['enabled']:
                status={**status,'uxp_ready':False,'message':'UXP 执行已禁用'}
            status={**status, 'extended_label_colors':len(label_colors)==12 and status.get('uxp_ready') is True}
            capabilities=UxpCapabilities.from_status(status).public_status(ready=status.get('uxp_ready') is True)
            if not capabilities['extended_label_colors']:
                label_colors=label_colors[:8]
            status={**status,'capabilities':capabilities}
            gradient = getattr(self,'gradient_editor',None)
            value = {"photoshop": status, "actions": ACTIONS, 'recent_documents':recent,
                     'gradient_clipboard':bool(gradient and gradient.clipboard),
                    "commands": Application.execution_contracts(self),
                    'tasks':self.tasks.snapshot(), 'photoshop_start':self.photoshop_launcher.snapshot(),
                    'language':read_language(self.runtime),
                    "label_colors": label_colors, 'label_colors_source':self.label_palette.source,
                    "version": APP_VERSION, "settings": self.preferences.get(), "plugin": self.plugins.status(), 'uxp':uxp,
                    "data_dir": str(self.runtime),
                    "service": service_identity(),
                    "spring_loaded_tools": self.spring_tools.state if getattr(self, "spring_tools", None) else "idle",
                    "application_update": self.application_updates.snapshot(),
                    "uxp_auto_update": self.uxp_auto.snapshot(), "diagnostics": self.diagnostics.snapshot(),
                    "filter_install": {**self.filter_install.state, **self.filter_install.inspection, "enabled": self.filter_install.enabled()},
                    "canvas_install": {**self.canvas_install.state, **self.canvas_install.inspection, "enabled": self.canvas_install.enabled()},
                    "extension_install": {**self.extension_install_state, "photoshop_running": bool(await asyncio.to_thread(self.uxp.running))},
                    "menu": {"ready": bool(self.desktop and self.desktop.hwnd),
                             "waiting_for_photoshop": bool(self.desktop and self.desktop.photoshop_absent is True),
                             "hwnd": self.desktop.hwnd if self.desktop else None,
                             "pid": self.desktop.process.pid if self.desktop and self.desktop.process else None,
                             "renderer": "Dear ImGui / C++ / DirectX 11",
                             "graphics": getattr(self.desktop,'graphics',{}) if self.desktop else {},
                             "visible": bool(self.desktop and self.desktop.visible),
                             "panel_context": self.desktop.panel_context.current if self.desktop and self.desktop.panel_context else {'kind': 'generic', 'label': '通用操作', 'source': 'fallback'},
                             "native_hotkeys": bool(self.desktop and self.desktop.native and self.desktop.native.poll() is None and self.desktop.ready.is_set()),
                             "hotkey_pid": self.desktop.native.pid if self.desktop and self.desktop.native else None},
                    "desktop": self.desktop.message if self.desktop else "无桌面模式",
                    "input_language": dict(self.desktop.input_language.report) if self.desktop and self.desktop.input_language else {'state':'unavailable'},
                    "input_focus": dict(self.desktop.input_focus.report) if self.desktop and self.desktop.input_focus else {'state':'unavailable'},
                    "input_diagnostics": input_report(self.desktop),
                    "input_service": input_svc,
                    "tray_error": self.tray.error if self.tray else ""}
            self.version_health.observe(value)
            value['version_health']=self.version_health.snapshot()
            value['stability']=self.stability.snapshot() if hasattr(self,'stability') else {}
            if self.health_audit_report is not None:
                value['health_audit'] = self.health_audit_report
            else:
                from .health_audit import evaluate_health_audit
                value['health_audit'] = evaluate_health_audit(value, hotkey_selftest=None)
            if getattr(getattr(self,'stability',None),'active',False):value['photoshop']={**value['photoshop'],'busy':True}
            value['extension_recovery']=self.extension_recovery.snapshot(value)
            return value
        if action == 'document.new':
            if args.get('params') not in (None, {}):raise ValueError('新建窗口入口不接受文档参数')
            if not self.desktop:raise RuntimeError('无桌面模式不提供新建窗口')
            if self.photoshop_launcher.active or self.operation_lock.locked() or self.bridge.busy:
                raise RuntimeError('操作进行中，请等待完成后重新选择；本次操作未接受')
            async with self.operation_lock:
                async with self.panel_lock:
                    if 'menu_epoch' in args and args['menu_epoch'] != self.desktop.menu_epoch:
                        return {'message':'已忽略旧菜单操作'}
                    result = await asyncio.to_thread(self.desktop.new_document)
            logging.info('Homepage New dialog request: %s', result)
            return result
        if action == 'document.recent':
            if not self.desktop or not isinstance(self.bridge,UxpBridge):raise RuntimeError('最近预设新建需要 UXP 执行端')
            params=args.get('params',{})
            if not isinstance(params,dict) or set(params)!={'preset_id'}:raise ValueError('请选择一个最近预设')
            if self.photoshop_launcher.active or self.operation_lock.locked() or self.bridge.busy:
                raise RuntimeError('操作进行中，请等待完成后重新选择；本次操作未接受')
            async with self.operation_lock:
                async with self.panel_lock:
                    if 'menu_epoch' in args and args['menu_epoch']!=self.desktop.menu_epoch:return {'message':'已忽略旧菜单操作'}
                    await asyncio.to_thread(self.desktop.require_home)
                    preset=self.recent_documents.resolve(params['preset_id'])
                try:
                    await self.broadcast({'type':'operation','busy':True,'action':'document.recent'})
                    async def before_new(target):
                        async with self.panel_lock:
                            if 'menu_epoch' in args and args['menu_epoch']!=self.desktop.menu_epoch:raise TaskCancelled('菜单已重新打开，未创建文档')
                            await asyncio.to_thread(self.desktop.require_home)
                            if params['preset_id'].startswith('clipboard_'):
                                await asyncio.to_thread(self.recent_documents.resolve,params['preset_id'])
                            await asyncio.to_thread(self.desktop.hide)
                    result=await self.bridge.execute_recent(preset,before_new)
                    await self.broadcast({'type':'notice','scope':'operation','ok':True,'message':result['message']})
                    return result
                except Exception as error:
                    await self.broadcast({'type':'notice','scope':'operation','ok':False,'message':str(error)})
                    raise
                finally:
                    await self.broadcast({'type':'operation','busy':self.bridge.busy})
        if action in ('mask.preview.update','mask.preview.commit'):
            from .mask_preview import dispatch_preview
            return await dispatch_preview(self,action,args)
        if action in ('layer.frame.commit','layer.frame.restore'):
            preview=getattr(self,'_frame_preview',None)
            if preview and preview.identity==args.get('frame_id'):
                preview.finish(action=='layer.frame.restore')
            return {'message':'已接收F松键状态'}
        if action == "action.execute":
            name = args.get("name")
            if name=='stability.internal':raise ValueError('测试命令仅能通过隔离测试入口执行')
            if name=='layer.focus':raise ValueError('请从图层搜索结果点击定位')
            if name=='dimension.apply':raise ValueError('请从尺寸标注窗口核对目标后应用')
            if name=='layer.arrange':raise ValueError('请从混合与阵列窗口核对目标后应用')
            if name in ('text.replace','text.split'):raise ValueError('请从文本工具预览后确认')
            if name=='gradient.effect':raise ValueError('请在叠加渐变编辑窗口确认')
            if name=='gradient.map':raise ValueError('请在渐变映射编辑窗口确认')
            if name=='document.recent':raise ValueError('请从首页最近预设列表选择尺寸')
            validate_command(name, args.get("params"))
            if name=='layer.moveToTarget':raise ValueError('请在剪切移动浮窗中选择目标位置')
            from .commands import CAPS_ACTIONS, SHAPE_TOOLS, DOCUMENT_CREATIONS
            if name in CAPS_ACTIONS and not isinstance(self.bridge,UxpBridge):
                raise ValueError("参考Caps快捷键需要更新并重载UXP 0.3.16")
            if name in SHAPE_TOOLS and (not isinstance(self.bridge,UxpBridge) or 'menu_epoch' not in args):
                raise ValueError('请通过 Photoshop 画布菜单选择形状工具')
            if name in ('layer.frame','shape.paint','shape.copyPaint','shape.pastePaint') and not isinstance(self.bridge,UxpBridge):raise ValueError('形状颜色需要UXP执行插件')
            if name in PAINT_CLIPBOARD and (not clipboard_context or not isinstance(self.bridge,UxpBridge)):
                raise ValueError('请从 Caps 剪贴板选择该操作')
            gradient_clipboard = None
            if name=='gradient.pasteLayers':
                editor = getattr(self,'gradient_editor',None)
                if not isinstance(self.bridge,UxpBridge) or 'menu_epoch' not in args or not editor or not editor.clipboard:
                    raise ValueError('请先在渐变编辑中复制，再从 Photoshop 图层菜单粘贴')
                gradient_clipboard = editor.clipboard
            if name=='editStyle' and not args.get('_wait_for_dialog'):
                if self._dialog_tasks or self.operation_lock.locked() or self.bridge.busy:
                    raise RuntimeError('请先结束当前操作或关闭图层样式窗口')
                worker=asyncio.create_task(self.dispatch('action.execute',{**args,'_wait_for_dialog':True}))
                self._dialog_tasks.add(worker)
                def finished(future):
                    self._dialog_tasks.discard(future)
                    try:future.result()
                    except asyncio.CancelledError:pass
                    except Exception as error:
                        logging.exception('Native style dialog operation failed')
                        asyncio.create_task(self.broadcast({'type':'notice','scope':'operation','ok':False,'message':str(error)}))
                worker.add_done_callback(finished)
                return {'message':'正在打开原生图层样式；确认或取消后任务结束'}
            if self._dialog_tasks and not args.get('_wait_for_dialog'):
                raise RuntimeError('请先关闭图层样式窗口')
            if self.photoshop_launcher.active:raise RuntimeError('Photoshop 正在启动或结果待确认，请等待就绪后重新选择')
            if isinstance(self.bridge,UxpBridge):self.require_uxp_enabled()
            logging.info("Script action requested: %s", name)
            return_to_menu=args.get('return_to_menu',False)
            if type(return_to_menu) is not bool or return_to_menu and (name!='shape.paint' or 'menu_epoch' not in args):
                raise ValueError('无效的颜色返回菜单请求')
            if not self.desktop:
                raise RuntimeError("无桌面模式不提供图层操作")
            exit_id=args.get('exit_isolation')
            if exit_id is not None and (name!='layer.frame' or not isinstance(exit_id,str) or len(exit_id)!=32 or
                    self.desktop.layer_context.get('isolation_id')!=exit_id or 'frame_id' in args):
                raise ValueError('当前文档的图层隔离已改变')
            frame_context=self.desktop.frame_input_context(args.get('frame_id'),args.get('input_guard')) if not exit_id and name in ('layer.frame','view.screenMode') else None
            gradient=getattr(self,'gradient_editor',None) if name=='layer.frame' and frame_context and 'frame_id' in args else None
            if gradient and not gradient.owns_overlay(frame_context.get('root')):gradient=None
            gradient_preview=gradient.preview if gradient and gradient.phase=='preview' else None
            if (self.operation_lock.locked() or self.bridge.busy) and not gradient_preview:
                raise RuntimeError("操作进行中，请等待完成后重新选择；本次操作未接受")
            frame_preview=None;frame_publisher=None;frame_stopped=asyncio.Event()
            if name=='layer.frame' and 'frame_id' in args:
                from .layer_frame import FramePreview
                if type(args['frame_id']) is not int or args['frame_id']<=0:raise ValueError('无效的F手势')
                frame_preview=self._frame_preview=FramePreview(args['frame_id'],solo=args.get('frame_solo') is True)
                frame_publisher=asyncio.create_task(frame_preview.pump(self.desktop,frame_stopped))
            try:
                if gradient:
                    paused_target=await gradient.suspend_for_frame(frame_context.get('root'))
                    if not frame_preview.solo:
                        frame_preview.gradient_target=paused_target
                async with self.operation_lock:
                    if name=='copyStyle' or name.startswith('shape.copy'):
                        style=getattr(self.desktop,'native_style',None)
                        if style:style.revoke()
                    # Reserve before any awaited focus/target work. A repeat
                    # arriving during that work is rejected, never postponed.
                    if not self.bridge.busy:
                        await self.broadcast({"type":"operation","busy":True,"action":name})
                    # require_layer_frame includes a fresh action-focus check.
                    frame_input=None
                    if not exit_id and name in ('layer.frame','view.screenMode'):
                        frame_input=await asyncio.to_thread(self.desktop.require_layer_frame,args.get('input_guard'),accepted=frame_context)
                    else:
                        await asyncio.to_thread(self.desktop.require_action_focus)
                    if name in ('moveToTop','moveToBottom','moveUp','moveDown','moveDocumentTop','moveDocumentBottom'):
                        await asyncio.to_thread(self.desktop.require_move_context,name)
                    async with self.panel_lock:
                        if 'menu_epoch' in args and args['menu_epoch'] != self.desktop.menu_epoch:
                            return {"message":"已忽略旧菜单操作"}
                        frozen_target=None
                        snapshot=getattr(self.desktop,'menu_layer_context',None)
                        source=None
                        if name in SHAPE_TOOLS and args.get('params'):
                            source=getattr(self,'canvas_shape_source',None)
                            if not source or source[:2]!=(args.get('menu_epoch'),name):
                                raise TaskCancelled('请重新打开形状面板读取当前工具设置')
                        if source and source[3] is not None:
                            frozen_target=source[3]
                        elif clipboard_context:
                            frozen_target=clipboard_context[1]
                        elif (name in SHAPE_TOOLS or (name in DOCUMENT_CREATIONS and 'menu_epoch' in args
                                and isinstance(self.bridge,UxpBridge))) and snapshot and not snapshot.get('layer_ids'):
                            from .layer_context import empty_canvas_target
                            frozen_target=empty_canvas_target(snapshot)
                        elif name=='collapseGroups' and 'menu_epoch' in args:
                            if not snapshot or not snapshot.get('collapse_group_ids'):
                                raise TaskCancelled('请从图层菜单选择需要折叠的组')
                            frozen_target={key:snapshot[key] for key in ('session','document_id','layer_ids','collapse_group_ids')}
                        elif isinstance(self.bridge,UxpBridge) and 'menu_epoch' in args and snapshot and (len(snapshot.get('layer_ids',[]))==1 or name in ('shape.paint','shape.pastePaint') and snapshot.get('shape_editor',{}).get('mask_batch') is True):
                            frozen_target={key:snapshot.get(key) for key in ('session','document_id','layer_ids')}
                            frozen_target['active_layer_id']=(snapshot.get('shape_editor',{}).get('active_layer_id') if name in ('shape.paint','shape.pastePaint') and snapshot.get('shape_editor',{}).get('mask_batch') else snapshot['layer_ids'][0])
                    async def before_dispatch(target):
                        async with self.panel_lock:
                            if frame_input:await asyncio.to_thread(self.desktop.require_layer_frame,frame_input,reserved=True)
                            if gradient:await asyncio.to_thread(gradient.require_target,target)
                            if name in ('moveToTop','moveToBottom','moveUp','moveDown','moveDocumentTop','moveDocumentBottom'):
                                await asyncio.to_thread(self.desktop.require_move_context,name)
                            if 'menu_epoch' in args and args['menu_epoch'] != self.desktop.menu_epoch:
                                raise TaskCancelled('菜单已重新打开，已取消旧操作')
                            if clipboard_context:
                                if await asyncio.to_thread(self.desktop.clipboard_workspace)!=clipboard_context[0]:
                                    raise TaskCancelled('剪贴板目标工作区已改变')
                            elif 'menu_epoch' in args and hasattr(self.desktop,'require_menu_layer_target'):
                                await asyncio.to_thread(self.desktop.require_menu_layer_target,name,target)
                            # A paused gradient already closed Caps. Avoid sending another
                            # hide and hotkey configuration while Photoshop is fitting.
                            if not return_to_menu and not (gradient and frame_preview.gradient_target and
                                    not self.desktop.visible and not self.desktop.menu_tools_active and
                                    not self.desktop.mask_preview):
                                if name in SHAPE_TOOLS and args.get('params'):
                                    if getattr(self,'canvas_shape_source',None) is not source:
                                        raise TaskCancelled('形状面板已关闭')
                                    self.desktop.begin_shape_draw(args['menu_epoch'])
                                    self.canvas_shape_source=None
                                    self.desktop.canvas_shape_epoch=None
                                if name=='collapseGroups' and 'menu_epoch' not in args:
                                    if not self.desktop.group_menu_idle():
                                        await asyncio.to_thread(self.desktop.hide_for_group_shortcut)
                                else:
                                    await asyncio.to_thread(self.desktop.hide)
                    # Frozen menu targets stay bound; direct UXP Caps actions capture
                    # in their single request and revalidate inside the write transaction.
                    if name=='view.screenMode':
                        result=await self.bridge.execute_screen_mode(frame_input['root'],before_dispatch,
                            lambda:self.desktop.require_layer_frame(frame_input,reserved=True))
                    elif exit_id:
                        result=await self.bridge.execute_frame(None,before_dispatch=before_dispatch,exit_id=exit_id)
                    elif frame_preview:
                        result=await self.bridge.execute_frame(frame_preview,before_dispatch=before_dispatch)
                    elif gradient_clipboard:
                        result=await self.bridge.execute_gradient_paste(gradient_clipboard,before_dispatch)
                    elif name=='shape.paint':
                        result=await self.bridge.execute_shape(args.get('params'),before_dispatch=before_dispatch,frozen_target=frozen_target)
                        if return_to_menu:
                            terminal=json.loads(result.get('result','{}'))
                            if terminal.get('verified') is not True or terminal.get('cancelled'):
                                raise RuntimeError('颜色结果未确认，未恢复普通菜单')
                    elif name in SHAPE_TOOLS and args.get('params'):
                        confirmed=False
                        try:
                            result=await self.bridge.execute(name,before_dispatch=before_dispatch,frozen_target=frozen_target,
                                                             tool_style=args['params'],style_source=source[2])
                            proof=json.loads(result['result'])
                            confirmed=(proof.get('verified') is True and proof.get('shape_mode') is True and
                                       proof.get('style_verified') is True and proof.get('tool')==name[5:]+'Tool')
                        finally:
                            self.desktop.finish_shape_draw(args['menu_epoch'],confirmed)
                    elif frozen_target is not None:
                        result=await self.bridge.execute(name,before_dispatch=before_dispatch,frozen_target=frozen_target)
                    elif isinstance(self.bridge,UxpBridge) and 'menu_epoch' not in args:
                        result=await self.bridge.execute(name,before_dispatch=before_dispatch,capture_current=True)
                    else:result = await self.bridge.execute(name, before_dispatch=before_dispatch)
                    if isinstance(self.bridge,UxpBridge):
                        self.desktop.layer_context=dict(self.bridge.layer_context)
                logging.info("Script action completed: %s", name)
                await self.broadcast({"type": "notice", "scope": "operation", "action": name, "ok": True, "message": result["message"]})
                return result
            except TaskCancelled as exc:
                await self.broadcast({"type":"notice", "scope":"operation", "action":name,
                                      "ok":True, "message":str(exc)})
                return {'message':str(exc), 'task_id':getattr(exc,'task_id',None),'cancelled':True}
            except Exception as exc:
                await self.broadcast({"type": "notice", "scope": "operation", "action": name, "ok": False, "message": str(exc)})
                raise
            finally:
                if frame_preview:
                    frame_stopped.set()
                    await asyncio.gather(frame_publisher,return_exceptions=True)
                    if getattr(self,'_frame_preview',None) is frame_preview:self._frame_preview=None
                if gradient:await gradient.finish_frame(frame_preview)
                if isinstance(self.bridge,PhotoshopBridge):
                    await self.broadcast({'type':'operation','busy':self.bridge.busy,'queue_ready':False,'queue_count':len(self.bridge._queue)})
                else:await self.broadcast({"type": "operation", "busy": self.bridge.busy})
        if action in ("panel.open", "panel.context", "panel.hide", "panel.toggle", "panel.dismiss", "panel.hold_begin", "panel.hold_release", "panel.hold_cancel", "panel.hold_pin", "panel.recover_tab"):
            if not self.desktop:
                return {"message": "当前运行在无桌面模式"}
            async with self.panel_lock:
                if 'menu_epoch' in args and args['menu_epoch'] != self.desktop.menu_epoch:
                    return {"message":"已忽略旧菜单事件"}
                if action in ("panel.open","panel.context") or action=="panel.toggle" and not self.desktop.visible:
                    await self.broadcast({"type":"popup.prepare","mode":"context" if action=="panel.context" else "quick"})
                options={}
                if 'menu_request' in args:
                    request=args['menu_request']
                    if action not in ('panel.hold_begin','panel.hide') or type(request) is not int or not 0<request<2**64:
                        raise ValueError('无效的菜单请求编号')
                    options['menu_request']=request
                tick=args.get('event_tick_ms')
                if action=='panel.recover_tab' or (action=='panel.hold_begin' and 'input_guard' in args):
                    options['input_guard']=args.get('input_guard')
                if action in ('panel.hold_begin','panel.toggle','panel.recover_tab') and type(tick) is int and 0<tick<2**64:
                    options['trigger_tick']=tick
                if action in ("panel.hold_begin","panel.hold_release","panel.recover_tab") and 'cursor' in args:
                    cursor=args['cursor']
                    if not isinstance(cursor,list) or len(cursor)!=2 or any(type(v) is not int or not -2147483648<=v<=2147483647 for v in cursor):
                        raise ValueError('无效的松键鼠标坐标')
                    options['cursor']=cursor
                return await asyncio.to_thread(getattr(self.desktop, action.split(".")[1]),**options)
        if action == "overlay.ready":
            if not self.desktop:
                raise RuntimeError("原生菜单未启动")
            self.desktop.attach(args.get("hwnd"), args.get("pid"), args.get("token"))
            return await self.dispatch("status", {})
        if action in ("control.open", "control.updates"):
            async with self.panel_lock:
                opener = self.control.open_updates if action == "control.updates" else self.control.open
                return await asyncio.to_thread(opener, asyncio.get_running_loop())
        if action == "ui.restore_tab_chrome":
            return await self.restore_tab_chrome(
                reason=(args or {}).get("reason", "manual"),
                manual=not bool((args or {}).get("auto")),
            )
        if action == "menu.settings.save":
            if not self.desktop or not self.desktop.visible or args.get("menu_epoch") != self.desktop.menu_epoch:
                raise RuntimeError("请从当前 Caps 菜单保存设置")
            changes = args.get("params")
            allowed = {"enabled", "right_click_hide", "gradient_direct_overlay", "gradient_layer_tint",
                       "remote_compatibility", "render_mode", "shortcuts", "shortcut_prefix", "shortcut_corner_tip", "auto_restore_tab_chrome"}
            if not isinstance(changes, dict) or not changes or changes.keys() - allowed:
                raise ValueError("无效的全局菜单设置")
            if "shortcuts" in changes:
                bindings = changes["shortcuts"]
                current = self.preferences.data["shortcuts"]
                if not isinstance(bindings, dict) or not bindings or bindings.keys() - (current.keys() - {"moveUp", "moveDown"}):
                    raise ValueError("无效的菜单快捷键")
                changes = {**changes, "shortcuts": {**current, **bindings}}
            return await self.dispatch("settings.save", {"settings": {**self.preferences.data, **changes}})
        if action == "settings.save":
            previous_url = self.preferences.data["update_url"]
            data = self.preferences.save(args.get("settings"))
            self.status_wake.set()
            if data["update_url"] != previous_url:
                self.plugins.update = None
            if self.desktop:
                self.desktop.apply_settings(data)
            if self.tray:
                self.tray.set_paused(not data.get("enabled", True))
            await self.broadcast({"type": "status", "data": await self.dispatch("status", {})})
            return {"message": "设置已保存并生效", "settings": data}
        if action == "logs.read":
            path = self.runtime / "service.log"
            if not path.exists():
                return {"text": "暂无日志"}
            with path.open("rb") as log:
                log.seek(0, 2)
                log.seek(max(0, log.tell()-65536))
                return {"text": "\n".join(log.read().decode("utf-8", errors="replace").splitlines()[-200:])}
        if action == "plugin.check":
            return await self.plugins.check(self.preferences.data["update_url"])
        if action == "plugin.download":
            return await self.plugins.download()
        if action in ("plugin.install", "plugin.rollback", "plugin.uninstall"):
            if self.operation_lock.locked() or self.bridge.busy or getattr(self.bridge,"_queue",[]):
                raise RuntimeError("请等待图层操作完成后再更换脚本包")
            async with self.operation_lock:
                if action == "plugin.install":
                    result, scripts = await asyncio.to_thread(self.plugins.install, args.get("token"), with_scripts=True)
                else:
                    result, scripts = await asyncio.to_thread(self.plugins.restore, action == "plugin.uninstall", with_scripts=True)
                self.bridge.replace_scripts(scripts)
            await self.broadcast({"type": "status", "data": await self.dispatch("status", {})})
            return {"message": "脚本包已切换并生效", "plugin": result}
        if action in ("service.restart", "service.restart.desktop", "service.restart.clean"):
            return await self.restart_backend(clean=action == "service.restart.clean")
        if action == "service.quit":
            if self.filter_installing:raise RuntimeError('请先完成或取消滤镜安装，再退出后台')
            if self.canvas_installing:raise RuntimeError('请先完成或取消画布组件安装，再退出后台')
            spring = getattr(self, "spring_tools", None)
            if spring and spring.task:
                await asyncio.shield(spring.task)
            active_op = self.bridge.has_active_operation() if hasattr(self.bridge, 'has_active_operation') else self.bridge.busy
            if self.operation_lock.locked() or active_op:raise RuntimeError("请先关闭图层样式窗口或等待操作结束，再退出后台")
            style=getattr(self.desktop,'native_style',None)
            if style:
                style.close()
                if style.locked():raise RuntimeError('请等待原生图层操作完成')
            # Let the response reach the browser before closing sockets.
            asyncio.get_running_loop().call_later(.2, self.stop_event.set)
            return {"message": "服务正在退出"}
        if action == "input.service.status":
            self._input_service_cache = None
            return await asyncio.to_thread(input_service.status)
        if action == "input.service.remove":
            # One elevation prompt per change; never run while a Photoshop
            # operation owns the lock.
            if self.operation_lock.locked() or self.bridge.busy:
                raise RuntimeError("请等待当前操作结束后再更改输入法服务")
            result = await asyncio.to_thread(input_service.request, "remove", self.runtime)
            self._input_service_cache = None
            await self.broadcast({"type": "status", "data": await self.dispatch("status", {})})
            return result
        raise ValueError("未知动作")


async def reuse(port, headless):
    client = AsyncHTTPClient()
    response = await client.fetch(f"http://127.0.0.1:{port}/api/health", request_timeout=2)
    health = json.loads(response.body)
    if health.get("app") != APP_ID:
        raise RuntimeError(f"端口 {port} 已被其他服务占用")
    running_version = health.get("version")
    if not running_version:
        # Older releases did not include a version in the health response.
        response = await client.fetch(f"http://127.0.0.1:{port}/api/status", request_timeout=3)
        running_version = json.loads(response.body).get("version")
    if running_version != APP_VERSION:
        raise RuntimeError(f"启动的是 v{APP_VERSION}，端口 {port} 正在运行 v{running_version or '未知'}。"
                           "请先通过托盘或后台管理退出旧服务，等待退出完成后再打开此版本；本次未切换版本。")
    if not headless:
        await client.fetch(HTTPRequest(f"http://127.0.0.1:{port}/api/service", method="POST",
                          headers={"Content-Type": "application/json"}, body=json.dumps({"action": "open"}), request_timeout=12))
    print(f"已复用运行中的 151500px-menu v{running_version}：http://127.0.0.1:{port}")


def _port_in_use(port):
    import socket
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
            probe.settimeout(0.15)
            return probe.connect_ex(("127.0.0.1", port)) == 0
    except OSError:
        return False


def pending_menu_document(desktop):
    """A fresh selection can outlive a cached no-document status after Open."""
    if not desktop or not desktop.visible or desktop.process is desktop.menu_document_host:
        return None
    from .layer_context import fresh
    epoch=desktop.menu_epoch
    delivery=desktop.menu_context_delivery
    selection=desktop.menu_layer_context or {}
    if (desktop.process and delivery.get('epoch')==epoch and delivery.get('accepted') is True
            and delivery.get('request_id') and delivery['request_id']==selection.get('menu_request_id')
            and selection.get('layer_ids') and fresh(selection)
            and getattr(desktop,'clipboard_epoch',None)!=epoch):
        return epoch
    return None


async def run(port=15151, headless=False, no_desktop=False, runtime=None, open_control=False):
    if _port_in_use(port):
        await reuse(port, headless)
        return
    app = Application(port, runtime=runtime)
    app.headless,app.no_desktop=headless,no_desktop
    try:
        server = app.listen(port, address="127.0.0.1", max_buffer_size=MAX_PACKAGE + 65536)
    except OSError:
        await app.bridge.close()
        from .table_pdf import close_glyph_worker
        await asyncio.to_thread(close_glyph_worker)
        await reuse(port, headless)
        return
    loop = asyncio.get_running_loop()

    async def notification(action):
        try:
            event_args = {}
            if isinstance(action, dict):
                event_args = {key:action[key] for key in ('menu_epoch','cursor','params','after_action','return_to_menu','input_guard','frame_id','frame_solo','event_tick_ms','menu_request') if key in action}
                action = action['action']
                if 'menu_epoch' in event_args and (not app.desktop or event_args['menu_epoch'] != app.desktop.menu_epoch):
                    return
            if action=='layer.tab':
                async with app.panel_lock:
                    if app.desktop and not app.closing and not app.updating and not app.stability.active:
                        await asyncio.to_thread(app.desktop.layer_tab,event_args['params'])
                return
            if action=='ui.restore_tab_chrome':
                app.schedule_restore_tab_chrome((event_args.get('params') or {}).get('reason','auto'))
                return
            mapping = {"toggle": "panel.toggle", "context": "panel.context", "open": "panel.open", "hide": "panel.hide", "dismiss": "panel.dismiss", "hold_begin": "panel.hold_begin", "hold_release": "panel.hold_release", "hold_cancel": "panel.hold_cancel", "control": "control.open", "quit": "service.quit"}
            mapping['control.updates'] = 'control.updates'
            mapping['service.restart'] = 'service.restart'
            mapping['hold_pin'] = 'panel.hold_pin'
            mapping['recover_tab'] = 'panel.recover_tab'
            mapping['menu.settings.save'] = 'menu.settings.save'
            mapping['tools.search']='menu.tools.open'
            mapping.update({name:name for name in ('menu.tools.open','menu.tools.request','menu.tools.preview','menu.tools.preferences')})
            mapping['document.new'] = 'document.new'
            move=getattr(app,'layer_move',None)
            if move:move.before_action(action)
            if action=='menu.context.retry':
                app.desktop.retry_menu_context(event_args.get('menu_epoch'))
                return
            if action=='canvas.shape.cancel':
                await app.cancel_canvas_shape(event_args['params']['epoch'])
                return
            if action=='canvas.shape.read':
                await app.read_canvas_shape(event_args)
                return
            if action=='text.thumbnail':
                if not getattr(app,'menu_tools',None):
                    from .menu_tools import MenuTools
                    app.menu_tools=MenuTools(app)
                await app.menu_tools.open_text_thumbnail(event_args['params'])
                return
            if action in ('cutMove','layer.move.execute','layer.move.cancel'):
                from .layer_move import LayerMoveManager
                if not isinstance(app.bridge,UxpBridge):raise RuntimeError('剪切移动需要 UXP')
                manager=getattr(app,'layer_move',None)
                if manager is None:app.layer_move=manager=LayerMoveManager(app)
                params=event_args.get('params',{})
                owner=manager.owner
                try:
                    if action=='cutMove':await manager.mark()
                    elif action=='layer.move.execute':await manager.execute(params,event_args.get('menu_epoch'))
                    elif manager.owner and params.get('epoch',manager.epoch)==manager.epoch:manager.clear()
                except Exception as error:
                    if action=='layer.move.execute' and manager.view and manager.epoch==params.get('epoch'):
                        manager.publish_target(manager.view)
                    logging.warning('Layer move %s stopped: %s',action,error)
                    if not owner:owner=app.desktop.target
                    if owner:await asyncio.to_thread(app.desktop.clipboard_feedback,owner,str(error))
                return
            if action=='isolation.exit':
                await app.dispatch('action.execute',{'name':'layer.frame','exit_isolation':event_args['params']['id']})
                return
            if action=='style.preflight':
                await app.style_preflight(event_args['params'])
                return
            if action in ('copyShapeFill','copyStyle','copyFillStyle','pasteStyle','clipboard.choice'):
                await app.clipboard_action(action,event_args)
                return
            if action in ('shape.copyPaint','shape.pastePaint','gradient.pasteLayers') and app.desktop:
                owner=await asyncio.to_thread(app.desktop.clipboard_workspace)
                labels={'shape.copyPaint':'已复制形状外观','shape.pastePaint':'已粘贴形状外观','gradient.pasteLayers':'已粘贴渐变'}
                try:
                    result=await app.dispatch('action.execute',{**event_args,'name':action})
                except Exception as error:
                    await asyncio.to_thread(app.desktop.clipboard_feedback,owner,str(error))
                    raise
                await asyncio.to_thread(app.desktop.clipboard_feedback,owner,
                    result['message'] if result.get('cancelled') else labels[action])
                return
            if action in ('gradient.offer','gradient.offer.fallback','gradient.open','gradient.effect.open','gradient.map.open'):
                from .gradient_editor import GradientEditor
                if not getattr(app,'gradient_editor',None):app.gradient_editor=GradientEditor(app)
                if action in ('gradient.offer','gradient.offer.fallback'):
                    await app.gradient_editor.offer(event_args['menu_epoch'],
                        event_args.get('params',{}).get('channel','fill'),legacy=action=='gradient.offer.fallback')
                elif action=='gradient.effect.open':
                    await app.gradient_editor.open(event_args,effect=True)
                elif action=='gradient.map.open':
                    await app.gradient_editor.open(event_args,map_edit=True)
                else:
                    await app.gradient_editor.open(event_args)
                return
            if action == "toggle_pause":
                next_enabled = not app.preferences.data.get("enabled", True)
                await app.dispatch("settings.save", {"settings": {**app.preferences.data, "enabled": next_enabled}})
                return
            mapping.update({name:name for name in ('mask.preview.update','mask.preview.commit')})
            mapping.update({name:name for name in ('layer.frame.commit','layer.frame.restore')})
            if action.startswith('document.recent.'):
                event_args['params']={'preset_id':action.removeprefix('document.recent.')}
                action='document.recent'
                mapping[action]=action
            await app.dispatch(mapping.get(action, "action.execute"), event_args if action in mapping else {**event_args,"name": action})
            if action=='menu.settings.save':
                app.desktop._send_menu_event({'type':'menu.settings.result','epoch':event_args['menu_epoch'],'ok':True})
        except Exception as exc:
            logging.exception("Desktop action failed")
            if action=='menu.settings.save' and app.desktop:
                app.desktop._send_menu_event({'type':'menu.settings.result','epoch':event_args.get('menu_epoch'),'ok':False,'message':str(exc)})
            if action in ('gradient.offer','gradient.offer.fallback','gradient.open','gradient.effect.open','gradient.map.open') and app.desktop:
                app.desktop._send_menu_event({'type':'gradient.open.failed','epoch':event_args.get('menu_epoch'),'message':str(exc)})
            if action in ('mask.preview.update','mask.preview.commit') and not getattr(app,'_mask_preview',None) and app.desktop:
                app.desktop.event({'type':'mask.preview','active':False,'failed':True,'message':str(exc)})
            if action in ('quit','service.quit','service.restart','service.restart.clean') and os.name == 'nt' and app.tray:
                title = '无法重启后台' if action in ('service.restart', 'service.restart.clean') else '无法退出后台'
                def _notify_quit_error(message=str(exc)):
                    try:
                        import ctypes
                        ctypes.windll.user32.MessageBoxW(0, message, '151500px-menu — ' + title, 0x00000030)
                    except Exception:
                        pass
                import threading
                threading.Thread(target=_notify_quit_error, daemon=True, name='quit-error-dialog').start()
            await app.broadcast({"type": "notice", "scope": "interaction", "ok": False, "message": str(exc)})
    def notify(action):
        loop.call_soon_threadsafe(lambda: asyncio.create_task(notification(action)))
    async def poll_filter():
        while not app.stop_event.is_set():
            if app.preferences.data.get("enabled", True):
                try:await app.sync_filter()
                except Exception:logging.exception('Filter installation check failed')
                try:await app.sync_canvas()
                except Exception:logging.exception('Canvas installation check failed')
            try:await asyncio.wait_for(app.stop_event.wait(),10)
            except asyncio.TimeoutError:pass
    async def poll_status():
        import ctypes as _ctypes
        import gc as _gc
        import time as _time
        from .com_worker import retire_stale_idle
        def _trim_process_memory():
            _gc.collect()
            if os.name == "nt":
                try:
                    _ctypes.windll.kernel32.SetProcessWorkingSetSize(
                        _ctypes.windll.kernel32.GetCurrentProcess(),
                        _ctypes.c_size_t(-1), _ctypes.c_size_t(-1))
                except Exception:
                    pass
        started_at = _time.monotonic()
        startup_trimmed = False
        was_idle = False
        refresh_epoch = None
        refresh_attempts = 0
        while not app.stop_event.is_set():
            app.status_wake.clear()
            if app.preferences.data.get("enabled", True):
                try:await app.sync_uxp_auto()
                except Exception:logging.exception('UXP follow update check failed')
            try:
                # The layer reader wakes us after the basic packet. A normal
                # cached status can still say "no document" for the previous
                # workspace. Refresh through the usual bridge and never derive
                # permission to edit from the selection or a cached title.
                epoch=pending_menu_document(app.desktop)
                if epoch!=refresh_epoch:
                    refresh_epoch,refresh_attempts=epoch,0
                refresh=epoch is not None and refresh_attempts<4
                if refresh:refresh_attempts+=1
                status=await app.dispatch("status", {"refresh":True} if refresh else {})
                if app.spring_tools:
                    app.spring_tools.observe(status)
                await app.broadcast({"type": "status", "data": status})
                try:await app.auto_maintain(status)
                except Exception:logging.exception('Auto maintenance check failed')
                try:await app.extension_recovery.observe(app,status)
                except Exception:logging.exception('Extension recovery check failed')
            except Exception:
                logging.exception('Status observation failed')
                app.version_health.observe({'version':APP_VERSION, '_status_unavailable':True})
                await app.broadcast({'type':'version-health','data':app.version_health.snapshot()})
            desktop=app.desktop
            editor = getattr(app, 'gradient_editor', None)
            if editor is not None and not (desktop and desktop.visible):
                try:editor.retire_idle_standby(45.0)
                except Exception:logging.exception('Gradient standby idle cleanup failed')
            try:await asyncio.to_thread(retire_stale_idle, 60.0)
            except Exception:logging.exception('COM worker idle cleanup failed')
            tool_observer=getattr(app,'tool_observer',None)
            if tool_observer and tool_observer.retire_after is not None:
                try:await asyncio.to_thread(tool_observer.retire_if_due)
                except Exception:logging.exception('Read-only tool observation cleanup failed')
            manager_open = bool(app.control.process and app.control.process.poll() is None)
            idle=desktop and not desktop.photoshop_foreground and not desktop.visible and not app.clients and not manager_open and not (
                app.bridge.busy or app.operation_lock.locked() or app.photoshop_launcher.active or app.stability.active)
            if (idle and not was_idle) or (not startup_trimmed and _time.monotonic() - started_at >= 8.0 and not (desktop and desktop.visible)):
                _trim_process_memory()
                startup_trimmed = True
            was_idle = bool(idle)
            try:
                checking = app.extension_recovery.incident and not app.extension_recovery.attempted
                delay=15 if idle and not checking else 3
                # Document metadata is published separately by UXP. Allow a
                # short, bounded catch-up while this exact menu is still open.
                if (refresh_epoch is not None and 0<refresh_attempts<4 and
                        pending_menu_document(desktop)==refresh_epoch):
                    delay=.12 * 2**(refresh_attempts-1)
                await asyncio.wait_for(app.status_wake.wait(),delay)
            except asyncio.TimeoutError:
                pass
    status_task = filter_task = None
    try:
        if os.name == "nt" and not no_desktop:
            app.desktop, app.tray = Desktop(f"http://127.0.0.1:{port}", notify, app.preferences.get(), app.runtime), Tray(notify, app.runtime)
            app.tray.set_paused(not app.preferences.data.get("enabled", True))
            app.tray.set_update_version(app.application_updates.snapshot()['available_version'])
            app.application_updates.on_checked = app.tray.set_update_version
            app.desktop.on_tray_warning = app.tray.set_warning
            app.desktop.status_changed=lambda:loop.call_soon_threadsafe(app.status_wake.set)
            def warm_gradient_window(epoch,owner):
                desktop=app.desktop
                if (not desktop or not desktop.visible or not owner or app.stop_event.is_set()
                        or (desktop.menu_epoch,desktop.target)!=(epoch,owner)
                        or getattr(desktop,'clipboard_epoch',None)==epoch):
                    return
                try:
                    if not getattr(app,'gradient_editor',None):
                        from .gradient_editor import GradientEditor
                        app.gradient_editor=GradientEditor(app)
                    app.gradient_editor.prewarm(desktop,owner)
                except Exception:
                    logging.warning('Gradient warmup skipped',exc_info=True)
            app.desktop.gradient_window_warmup=lambda epoch,owner:loop.call_soon_threadsafe(warm_gradient_window,epoch,owner)
            pending=getattr(getattr(app.bridge,'transport',None),'pending',None)
            app.desktop.overlay_can_idle=lambda:not (app.bridge.busy or app.operation_lock.locked() or
                app.stability.active or app.photoshop_launcher.active or app.updating or
                pending and (pending.value or pending.error))
            app.bridge.focus_guard = app.desktop.require_action_focus
            if isinstance(app.bridge,UxpBridge):app.bridge.document_guard=app.desktop.require_home
            if isinstance(app.bridge,UxpBridge):
                from .native_style import NativeStyleLock
                from .spring_tools import SpringTools
                app.spring_tools = SpringTools(app)
                app.operation_lock=app.desktop.native_style=NativeStyleLock(app.runtime)
                app.desktop.refresh_native_style=lambda owner:app.operation_lock.refresh(app.bridge.clipboard_protocol,
                    lambda:app.desktop.overlay_can_idle() and app.uxp.enabled and not app.closing and
                    not app._dialog_tasks and app.preferences.data.get('enabled',True),owner)
                app.desktop.layer_context_provider=app.bridge.read_layer_context
                app.desktop.layer_context_watch_folder=lambda:app.bridge.layer_context_folder
                app.desktop.input_language_busy=lambda:app.bridge.busy or app.operation_lock.locked() or app.photoshop_launcher.active
                app.desktop.thumbnail_allowed=lambda:app.uxp.enabled and not app.updating and not app.bridge.busy and not (
                    app.operation_lock.locked() or app.panel_lock.locked() or app.stability.active or app.photoshop_launcher.active)
                from .input_tool import ToolObservation
                tool_observer=app.tool_observer=ToolObservation(app.bridge.transport)
                app.desktop.input_language_tool=tool_observer.read
                app.desktop.input_language_reconcile=tool_observer.reconciler()
                app.desktop.input_focus_reconcile=tool_observer.reconciler()
                app.desktop.input_tool_event=tool_observer.event
                app.desktop.input_tool_event_detail=tool_observer.event_detail
                app.desktop.input_tool_state=tool_observer.state
                app.desktop.read_new_input_tool=tool_observer.read_new
                app.desktop.input_tool_observation=tool_observer.snapshot
                app.desktop.menu_context_requester=app.bridge.request_menu_context
                app.desktop.menu_context_canceller=app.bridge.cancel_menu_context
            await asyncio.gather(
                asyncio.to_thread(app.desktop.start),
                asyncio.to_thread(app.tray.start),
            )
            if app.tray.error:
                logging.error("Tray: %s", app.tray.error)
            if open_control or not headless:
                uxp_install = await asyncio.to_thread(app.uxp.status)
                if open_control or (app.preferences.data["open_control_on_start"] or
                                    isinstance(app.bridge,UxpBridge) and (not uxp_install['installed'] or uxp_install['error'])):
                    await app.dispatch("control.open", {})
        status_task = asyncio.create_task(poll_status())
        filter_task = asyncio.create_task(poll_filter())
        app.application_updates.schedule=asyncio.create_task(app.application_updates.periodic())
        asyncio.create_task(app.photoshop_launcher.resume())
        print(f"151500px-menu：http://127.0.0.1:{port}", flush=True)
        for sig in (signal.SIGINT, signal.SIGTERM):
            signal.signal(sig, lambda *_: loop.call_soon_threadsafe(app.stop_event.set))
        await app.stop_event.wait()
        reopen_control = bool(app.control.process and app.control.process.poll() is None)
    finally:
        app.closing=True
        app.stop_event.set()
        if filter_task:
            await filter_task
        await app.diagnostics.close()
        await app.stability.close()
        await app.version_health.close()
        await app.application_updates.close()
        if getattr(app,'gradient_editor',None):await app.gradient_editor.close()
        if status_task:
            status_task.cancel()
            await asyncio.gather(status_task, return_exceptions=True)
        server.stop()
        if app.spring_tools:
            await app.spring_tools.close()
        for client in tuple(app.clients):
            client.close()
        if app.desktop:
            await asyncio.to_thread(app.desktop.close)
        if app.restart_requested and getattr(app, 'tool_observer', None):
            if not await asyncio.to_thread(app.tool_observer.finish_for_restart):
                logging.warning('Retaining unconfirmed read-only tool observation across restart')
        if app.tray:
            await asyncio.to_thread(app.tray.close)
        await asyncio.to_thread(app.control.close, True)
        try:
            from .table_pdf import close_glyph_worker
            await asyncio.to_thread(close_glyph_worker)
        except Exception:
            logging.exception('Glyph worker cleanup failed')
        try:
            from .com_worker import close_idle
            await asyncio.to_thread(close_idle)
        except Exception:
            logging.exception('COM worker cleanup failed')
        try:
            from .text_plan import _close_evaluator
            await asyncio.to_thread(_close_evaluator)
        except Exception:
            logging.exception('Text plan worker cleanup failed')
        await app.photoshop_launcher.close()
        await app.bridge.close()
        if app.restart_requested or app.updating:
            try:
                from .clean_restart import cleanup_transient_state, terminate_lingering_app_helpers
                summary = None
                if app.restart_requested:
                    pending = getattr(getattr(app.bridge, 'transport', None), 'pending', None)
                    has_pending = bool(pending and (pending.value or pending.error))
                    uxp_storage = getattr(getattr(app.bridge, 'transport', None), 'storage', None)
                    summary = await asyncio.to_thread(
                        cleanup_transient_state, app.runtime, uxp_storage, has_pending_write=has_pending
                    )
                killed = []
                if os.name == 'nt' and getattr(sys, 'frozen', False):
                    killed = await asyncio.to_thread(terminate_lingering_app_helpers, Path(sys.executable).parent)
                logging.info('Shutdown helper teardown complete: updating=%s summary=%s lingering_helpers=%s',
                             app.updating, summary, killed)
            except Exception:
                logging.exception('Shutdown helper teardown failed')
    if app.restart_requested:
        return {'open_control': reopen_control, 'via_desktop': bool(getattr(app, 'restart_via_desktop', False))}


def input_service_helper(argv):
    """Elevated helper: only writes the machine registration and a receipt."""
    parser = argparse.ArgumentParser(description="151500px-menu 输入法服务安装助手")
    parser.add_argument("--input-service", choices=("remove",), required=True)
    parser.add_argument("--receipt", required=True)
    args = parser.parse_args(argv)
    value = input_service.apply_privileged(args.input_service, args.receipt)
    return 0 if value.get("ok") else 1


def cli():
    if "--input-service" in sys.argv:
        raise SystemExit(input_service_helper(sys.argv[1:]))
    parser = argparse.ArgumentParser(description="151500px-menu 本地应用")
    parser.add_argument("--port", type=int, default=15151)
    parser.add_argument("--headless", action="store_true", help="启动后台且不自动打开管理窗口")
    parser.add_argument("--open-control", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--no-desktop", action="store_true", help="禁用窗口、快捷键和托盘")
    parser.add_argument("--data-dir", type=Path, help="自定义设置、插件和日志存储目录")
    parser.add_argument("--wait-pid", type=int, default=0, help=argparse.SUPPRESS)
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("端口必须为 1–65535")
    if args.wait_pid > 0 and args.wait_pid != os.getpid():
        from .clean_restart import wait_for_pid_exit
        wait_for_pid_exit(args.wait_pid, timeout=6.0)
    try:
        runtime = args.data_dir.resolve() if args.data_dir else runtime_dir()
        try:
            runtime.mkdir(parents=True, exist_ok=True)
            handler = logging.handlers.RotatingFileHandler(runtime / "service.log", maxBytes=1024*1024, backupCount=3, encoding="utf-8")
        except PermissionError as exc:
            # Keep the original profile and its pending requests. A fallback
            # directory would look like a fresh install and retry setup.
            raise RuntimeError(
                f"无法写入后台数据目录或日志文件：{exc.filename or runtime}。\n"
                "请从当前用户的安装目录以普通权限打开后台，并确认数据目录可写。"
            ) from exc
        logging.basicConfig(handlers=[handler], level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
        restart = asyncio.run(run(args.port, args.headless, args.no_desktop, runtime, args.open_control))
        if restart:
            command = [sys.executable]
            if not getattr(sys, 'frozen', False):
                command.append(str(ROOT / 'main.py'))
            command.extend(['--port', str(args.port), '--data-dir', str(runtime), '--wait-pid', str(os.getpid())])
            if args.headless:command.append('--headless')
            if args.no_desktop:command.append('--no-desktop')
            if restart['open_control']:command.append('--open-control')
            logging.shutdown()
            launched = False
            if restart.get('via_desktop') and os.name == 'nt':
                from .process_integrity import launch_via_desktop_explorer
                launched = launch_via_desktop_explorer(command[0], subprocess.list2cmdline(command[1:]), Path(command[0]).parent)
            if not launched:
                subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                 env={**os.environ, 'PYINSTALLER_RESET_ENVIRONMENT':'1'},
                                 creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    except KeyboardInterrupt:
        pass
    except Exception as exc:
        logging.exception("Startup failed")
        if os.name == "nt" and getattr(sys, "frozen", False) and not args.headless:
            import ctypes
            ctypes.windll.user32.MessageBoxW(None, str(exc), "151500px-menu — 启动失败", 0x10)
        raise SystemExit(str(exc)) from exc
