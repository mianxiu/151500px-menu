"""One request-bound preview mailbox; replace values, never queue mutations."""
import json
import math
import threading
import time
import asyncio
import logging
from pathlib import Path

from .shape_paint import parameters, paint as checked_paint
from .tasks import TaskCancelled


def overlay_bytes(value):
    # The editor, the frame mailbox and direct apply must budget the same
    # representation. Escaping every non-ASCII name can overflow a valid stack.
    return json.dumps(value, ensure_ascii=False, separators=(',', ':'), allow_nan=False).encode('utf-8')


def _effect_frame_matches(value, seq):
    # A verified no-op can acknowledge the frame without redrawing. A
    # progress message alone is never a frame or a transaction receipt.
    return (value.get('phase')=='preview' and type(value.get('seq')) is int
            and 0<value['seq']==value['frame']<=seq
            and type(value.get('updates')) is int and 0<value['updates']<=value['seq']
            and type(value.get('redraw_completed')) is bool
            and type(value.get('plugin_time_ms')) is int and value['plugin_time_ms']>0)


def checked_effect_order(order, count=None):
    if (not isinstance(order,list) or not 2<=len(order)<=32 or
            count is not None and len(order)!=count or any(type(i) is not int for i in order)
            or sorted(order)!=list(range(len(order)))):
        raise ValueError('无效的渐变叠加顺序')
    return order.copy()


EFFECT_MODES=frozenset('''normal dissolve darken multiply colorBurn linearBurn darkerColor lighten screen
    colorDodge linearDodge lighterColor overlay softLight hardLight vividLight linearLight pinLight hardMix
    difference exclusion subtract divide hue saturation color luminosity'''.split())


def checked_effect_stack(rows, count=32):
    if not isinstance(rows,list) or not 1<=len(rows)<=32:
        raise ValueError('渐变叠加需保留 1 至 32 条')
    result=[]
    for row in rows:
        if (not isinstance(row,dict) or set(row)-{'source','mode','opacity','enabled','gradient','name'} or
                type(row.get('source')) is not int or not 0<=row['source']<count or
                type(row.get('enabled')) is not bool or not isinstance(row.get('mode'),str) or row['mode'] not in EFFECT_MODES or
                type(row.get('opacity')) not in (int,float) or not 0<=row['opacity']<=100):
            raise ValueError('渐变叠加属性无效')
        item=dict(row)
        if 'name' in item:
            name=item['name']
            if (not isinstance(name,str) or not name.strip() or len(name.encode('utf-8'))>192 or
                    any(ord(c)<32 or ord(c)==127 for c in name)):
                raise ValueError('渐变叠加名称无效或过长')
        if 'gradient' in item:
            fill=checked_paint(item['gradient'])
            if fill['kind']!='gradient' or fill['enabled'] is not True:
                raise ValueError('渐变叠加类型无效')
            item['gradient']=fill
        result.append(item)
    return result


class MaskPreview:
    def __init__(self, epoch, paint, *, trace=False):
        self.epoch = epoch
        self.trace = trace is True
        self.paint = parameters(paint)
        self.effect_changes = []
        self.effect_stack = None
        self.creating_overlay = False
        self.can_clear_overlays = False
        self.effect_order = []
        self.can_reorder = False
        self.multi_edit = False
        self.has_mask = 'mask' in self.paint
        self.revision = self.paint['revision']
        self.phase = 'preview'
        self.return_to_menu = False
        self.seq = 1
        self.paint_seq = self.seq
        self.gradient_overlay = False
        self.menu_gradient_view = False
        self.prepared = False
        self.native_view = False
        self.pause_rotation = False
        self.rotation_exit = None
        self.rotation_ready = 0
        self.navigation = None
        self.pending_zoom = []
        self.zoom_origin = None
        self.view_ack = 0
        self.published_navigation = 0
        self.frame_ack = 0
        self.view_ready = False
        self.released_seq = 0
        self.binding = None
        self.lock = threading.Lock()
        self.publish_lock = threading.Lock()
        self.published = None
        self.published_at = 0
        self.closed = False
        self.feedback_shown = False
        self.progress_serial = -1
        self.progress_value = None
        self.effect_progress = False
        self.execution_check = None
        self.execution_exited = False
        self.publish_notifier = None
        self.terminal_requested_at = None
        self.terminal_published_at = None

    def set_publish_notifier(self, notifier):
        with self.lock:
            self.publish_notifier = notifier

    @staticmethod
    def notify_publisher(notifier):
        if notifier:
            try:notifier()
            except RuntimeError:pass  # A closed event loop cannot alter the original transaction.

    def execution_finished(self):
        if not self.execution_exited and self.execution_check:
            try:self.execution_exited=self.execution_check() is True
            except (OSError,ValueError,TypeError):return False
        return self.execution_exited

    def update(self, paint, commit=False, return_to_menu=False, *, immediate=False, effect_changes=None, effect_order=None, effect_stack=None):
        if type(return_to_menu) is not bool or return_to_menu and not commit:
            raise ValueError("返回菜单只能确认当前预览")
        value = parameters(paint)
        changes=effect_changes or []
        order=checked_effect_order(effect_order) if effect_order is not None else []
        if (self.effect_stack is None)!=(effect_stack is None) or effect_stack is not None and (order or changes):
            raise ValueError('渐变叠加预览协议已改变')
        if effect_stack==[]:
            if not (self.can_clear_overlays if commit else self.creating_overlay):
                raise ValueError('未确认清空渐变叠加')
        elif effect_stack is not None:effect_stack=checked_effect_stack(effect_stack)
        if order and not (self.multi_edit and self.can_reorder):
            raise ValueError('当前预览不支持渐变叠加重排')
        if changes and not self.multi_edit:
            raise ValueError('当前预览不支持多条叠加渐变')
        if value['revision'] != self.revision or ('mask' in value) != self.has_mask or value.get('mask_batch')!=self.paint.get('mask_batch'):
            raise ValueError('预览草稿身份已改变')
        with self.lock:
            if self.closed or self.execution_exited or self.phase != 'preview':
                return False
            # Drag events can quantize to the same mask or gradient. A commit
            # always gets its own sequence, even when its paint is unchanged.
            if not commit and value == self.paint and changes==self.effect_changes and order==self.effect_order and effect_stack==self.effect_stack:
                return True
            self.effect_stack=effect_stack
            self.effect_changes=changes
            self.effect_order=order
            self.paint = value
            self.seq += 1
            self.paint_seq = self.seq
            if commit:
                self.pending_zoom.clear()
                self.phase = 'commit'
                self.return_to_menu = return_to_menu
                self.terminal_requested_at = time.perf_counter()
            notifier = self.publish_notifier
        self.notify_publisher(notifier)
        return True

    def _align_zoom(self, nav, view):
        # PS 24 rounds each physical dimension separately. At 200% this
        # can produce half-pixel logical dimensions and skew rotated axes.
        # Pick the nearest common whole-pixel projection, measured from the
        # gesture start, never from an intermediate (possibly delayed) frame.
        if not self.zoom_origin or self.zoom_origin[0] != nav['gesture']:
            self.zoom_origin = None
            if not view or not view.get('matrix') or not view.get('document'):
                return
            w,h = view['document']
            if not all(0 < v <= 2560 and int(v) == v for v in (w,h)):
                return
            divisor = math.gcd(int(w),int(h))
            scale = math.hypot(*view['matrix'][:2])
            # Avoid turning small drags into large jumps on coprime canvases.
            if not scale or divisor < 8:
                return
            self.zoom_origin = nav['gesture'], divisor / scale
        dx = nav['dx']
        if abs(dx) < 3:
            nav['dx'] = 0
            return
        unit = 140 * nav['dpi']
        origin = self.zoom_origin[1]
        # Beyond three octaves the host already clamps to 50% or 400%.
        if abs(dx) >= 3 * unit:
            return
        projected = max(1, round(origin * 2**(dx / unit)))
        aligned = unit * math.log2(projected / origin)
        # The UXP endpoint interprets a short release as a zoom-in click.
        if abs(aligned) < 3.001:
            projected = math.ceil(origin * 2**(3.001/unit)) if dx > 0 else math.floor(origin * 2**(-3/unit))
            if projected < 1:
                return
        # PS 24 rounds up at a physical pixel boundary. A positive floating
        # point error at 230/75, for example, produces 920.5 instead of 920.
        # Stay just inside the same pixel, below 0.001 px at the host limit.
        nav['dx'] = unit * math.log2(projected * (1 - 1e-8) / origin)

    def navigate(self, event, *, view=None):
        with self.lock:
            if not self.view_ready or self.phase != 'preview' or self.closed or self.execution_exited:
                return
            if (any(type(event.get(k)) is not int for k in ('gesture','dx','dy')) or
                    not 0 < event['gesture'] < 2**32 or max(abs(event['dx']),abs(event['dy'])) > 65535 or
                    type(event.get('dpi')) not in (int,float) or not .5 <= event['dpi'] <= 8 or
                    type(event.get('fit',False)) is not bool or type(event.get('rotate',False)) is not bool or
                    event.get('rotate') and (event.get('fit') or event['zoom'] or event['dx'] or event['dy']) or
                    any(type(event.get(k)) is not bool for k in ('zoom','end'))):
                raise ValueError('无效渐变导航参数')
            l,t,r,b = self.gradient_view['viewport']
            nav = dict(w=r-l,h=b-t, **{k:event[k] for k in ('gesture','dx','dy','dpi','zoom','end')})
            if event.get('fit'):
                nav['fit'] = True
            if event.get('rotate'):
                nav['rotate'] = True
            # The UXP gesture is absolute. A release at the last position
            # only differs from motion for a Z click (which doubles zoom).
            last = self.navigation
            if last and last.get('rotate') and not last['end'] and not nav.get('rotate'):
                return
            if nav['zoom'] and not nav.get('fit'):
                # Each click doubles the *previous* view. The one-slot preview
                # mailbox may coalesce positions within a drag, never two clicks.
                if self.binding and last and last['zoom'] and not last.get('fit') and last['end'] and abs(last['dx'])<3:
                    if nav['gesture']==last['gesture']:
                        return
                    if self.view_ack < last['serial']:
                        if self.pending_zoom and self.pending_zoom[-1]['gesture']==nav['gesture']:
                            if not self.pending_zoom[-1]['end']:
                                self.pending_zoom[-1]=nav
                        elif len(self.pending_zoom)<8 and not any(n['gesture']==nav['gesture'] for n in self.pending_zoom):
                            self.pending_zoom.append(nav)
                        return
                self._align_zoom(nav, view)
            else:
                self.pending_zoom.clear()
            if last and not nav.get('rotate') and not last.get('rotate') and not nav.get('fit') and not last.get('fit') and all(
                    last[k] == nav[k] for k in ('gesture','dx','dy','dpi','zoom','w','h')):
                if last['end'] or not nav['end'] or not nav['zoom'] or abs(nav['dx']) >= 3:
                    return
            self.seq += 1
            self.navigation = dict(nav, serial=self.seq)
            self.navigation_started = time.perf_counter()
            notifier = self.publish_notifier
        self.notify_publisher(notifier)

    def acknowledge_navigation(self, serial, view=None):
        with self.lock:
            if (type(serial) is not int or self.phase!='preview' or self.closed or self.execution_exited or
                    not self.navigation or not 1 < serial <= self.published_navigation or
                    not self.view_ack < serial <= self.navigation['serial']):
                return False
            self.view_ack=serial
            if serial!=self.navigation['serial'] or not self.pending_zoom:
                return True
            # Use the confirmed projection for the next gesture. Nothing is
            # resubmitted on timeout, lost receipts, cancel or terminal exit.
            nav=self.pending_zoom.pop(0)
            self._align_zoom(nav,view)
            self.seq+=1
            self.navigation=dict(nav,serial=self.seq)
            self.navigation_started=time.perf_counter()
            notifier=self.publish_notifier
        self.notify_publisher(notifier)
        return True

    def awaiting_navigation(self, now):
        # Only poll faster during the first few frames of an actual Z/F/R
        # gesture. Keep the normal cadence while idle or if PS is blocked.
        with self.lock:
            return (self.phase == 'preview' and self.native_view and self.view_ready and
                    self.navigation is not None and self.view_ack < self.navigation['serial'] and
                    now - self.navigation_started < .100)

    def view_receipt(self):
        with self.lock:
            if not self.binding or not self.native_view or self.phase != 'preview':
                return
            if self.view_ready and self.frame_ack>=self.seq and (not self.navigation or self.view_ack >= self.navigation['serial']):
                return
            folder,identity = self.binding
            seq = self.seq
        try:
            path = folder/('mask-preview-status-'+identity['id']+'.json')
            if path.stat().st_size > 65536:return
            value = json.loads(path.read_bytes())
            if (value['id']==identity['id'] and value['session']==identity['session'] and
                    value['phase']=='preview' and type(value['seq']) is int and 0<value['seq']<=seq and
                    (self.view_ready or value.get('refresh_path')=='batch' or
                     self.prepared and value['seq']==1 and value.get('prepared') is True and value.get('updates')==0 and
                     value.get('redraw_completed') is False and 'navigation' not in value)):
                self.frame_ack=max(self.frame_ack,value['seq'])
                return value
        except (OSError,ValueError,KeyError,TypeError):
            return

    def release_drag(self):
        # No new paint or sequence. A release just lets the legacy dock draw
        # its most recent validated sample without waiting for a quiet period.
        with self.lock:
            if (not self.gradient_overlay or self.native_view or self.phase!='preview' or self.closed
                    or self.execution_exited or self.released_seq==self.seq):
                return
            self.released_seq=self.seq
            notifier=self.publish_notifier
        self.notify_publisher(notifier)

    def cancel(self, *, rotation_exit=None):
        notifier = None
        with self.lock:
            if not self.closed and self.phase == 'preview':
                if self.pause_rotation and self.native_view and self.view_ready:
                    self.rotation_exit = rotation_exit
                self.pending_zoom.clear()
                self.phase = 'cancel'
                self.seq += 1
                self.terminal_requested_at = time.perf_counter()
                notifier = self.publish_notifier
        self.notify_publisher(notifier)

    def bind(self, folder, request):
        with self.lock:
            self.binding = (Path(folder), {key: request[key] for key in ('id', 'session', 'token')})
            self.effect_progress = request.get('effect_progress_v1') is True
        self.publish()

    def publish(self):
        # Called by the dedicated publisher, never by the hook/window thread.
        # Serialize publishers, copying state under a separate short lock so
        # a filesystem delay never blocks UI updates or cancellation.
        from .uxp_bridge import publish_request
        with self.publish_lock:
            with self.lock:
                if not self.binding or self.closed:return
                folder, identity = self.binding
                # Only the legacy JSX renderer consumes the dragging hint.
                dragging=self.gradient_overlay and not self.native_view and self.phase=='preview' and self.released_seq!=self.seq
                key=(identity['id'],self.seq,dragging)
                if key==self.published and time.monotonic()-self.published_at<.5:return
                value = {**identity, 'seq': self.seq, 'phase': self.phase,
                         'lease_until_ms': int(time.time()*1000)+4000, 'paint': self.paint}
                if self.effect_stack is not None and self.phase!='cancel':
                    value['paint']={**self.paint,'effect_stack':self.effect_stack}
                if self.effect_changes and self.phase!='cancel':
                    value['paint']={**self.paint,'effect_changes':self.effect_changes}
                if self.effect_order and self.phase!='cancel':
                    value['paint']={**value['paint'],'effect_order':self.effect_order}
                if self.navigation and self.phase=='preview':
                    value['navigation']=self.navigation
                if self.phase=='cancel' and self.rotation_exit:
                    value['rotation_exit']=self.rotation_exit
                if self.prepared and self.seq==1 and self.phase=='preview':
                    value['prepare_only']=True
                if dragging:value['dragging']=True
            data = overlay_bytes(value)
            # The optional hint must never reduce the maximum accepted paint size.
            if dragging and len(data)>16384:
                del value['dragging']
                data=overlay_bytes(value)
            if len(data) > 16384:
                raise ValueError('预览草稿超出协议长度')
            temporary = folder/(identity['id']+'.preview.tmp')
            temporary.write_bytes(data)
            publish_request(temporary, folder/('mask-preview-'+identity['id']+'.json'))
            if 'navigation' in value:
                with self.lock:
                    self.published_navigation=value['navigation']['serial']
            if value['phase'] in ('commit','cancel'):
                with self.lock:
                    if self.terminal_published_at is None:self.terminal_published_at=time.perf_counter()
            self.published=key;self.published_at=time.monotonic()

    def progress(self, read=True):
        """Read presentation-only evidence. Never changes execution or terminal state."""
        with self.lock:
            binding, phase, closed, seq = self.binding, self.phase, self.closed, self.seq
        if closed:return None
        if binding and read and not (self.native_view and phase=='preview' and self.frame_ack):
            folder, identity = binding
            try:
                path=folder/('preview-progress-'+identity['id']+'.json')
                if path.stat().st_size>4096:raise ValueError('Progress size')
                value=json.loads(path.read_text('utf-8-sig'))
                if (isinstance(value,dict) and all(value.get(k)==identity[k] for k in identity)
                    and type(value.get('serial')) is int and value['serial']>self.progress_serial
                    and value.get('stage') in ('prepare','read','write','verify','redraw','ready','restore','restore-verify','restore-redraw','commit')
                    and type(value.get('done')) is int and type(value.get('total')) is int
                    and 0<=value['done']<=value['total']<=256
                    and type(value.get('frame')) is int and 0<=value['frame']<=2147483647
                    and (not self.effect_progress or value['stage']!='ready' or _effect_frame_matches(value,seq))):
                    self.progress_serial=value['serial']
                    self.progress_value={k:value[k] for k in ('stage','done','total','frame','serial')}
            except (OSError,ValueError,TypeError):pass
        value=dict(self.progress_value or {'stage':'prepare','done':0,'total':0,'frame':0,'serial':0})
        if self.native_view and phase=='preview' and self.frame_ack:
            value=dict(stage='ready',frame=self.frame_ack,serial=self.frame_ack,done=0,total=0)
        value.update(type='preview.progress',epoch=self.epoch,phase=phase,
                     operation='批量羽化／密度' if self.paint.get('mask_batch') else '填充／描边／蒙版')
        # Cancellation has been requested, not necessarily accepted by PS yet.
        if phase=='cancel' and not value['stage'].startswith('restore'):
            value.update(stage='cancel-wait',done=0,total=0)
        elif phase=='preview' and value['stage']=='ready' and value['frame']<seq:value.update(stage='latest',done=0,total=0)
        elif phase=='commit' and value['stage']=='ready':value.update(stage='commit',done=0,total=0)
        return value

    def close(self):
        with self.lock:
            self.closed = True


async def dispatch_preview(app, action, args):
    from .uxp_bridge import UxpBridge
    if not isinstance(app.bridge,UxpBridge) or not app.desktop:
        raise RuntimeError('实时预览需要桌面菜单和 UXP 0.3.32')
    epoch=args.get('menu_epoch')
    if type(epoch) is not int or epoch!=app.desktop.menu_epoch:
        raise ValueError('预览菜单已过期')
    if args.get('after_action') is not None:raise ValueError('调色后的移动衔接已移除，请先确认调整')
    return_to_menu=args.get('return_to_menu',False)
    if type(return_to_menu) is not bool or return_to_menu and action!='mask.preview.commit':
        raise ValueError('无效的返回菜单请求')
    current=getattr(app,'_mask_preview',None)
    if current:
        if current.epoch!=epoch:raise RuntimeError('上一项预览尚未结束')
        if action=='mask.preview.commit':
            if not current.update(args.get('params'),commit=True,return_to_menu=return_to_menu):
                raise RuntimeError('预览正在收尾，不会重复确认')
            if not return_to_menu:await asyncio.to_thread(app.desktop.hide)
        elif not current.update(args.get('params')):
            raise RuntimeError('预览已结束，本次更新未应用')
        return {'message':'已更新当前预览'}
    if action!='mask.preview.update':raise RuntimeError('预览已结束，未重复提交')
    app.require_uxp_enabled()
    if (app.operation_lock.locked() or app.bridge.busy or getattr(app,'_mask_preview',None)
            or app.photoshop_launcher.active or not app.desktop.visible
            or epoch!=app.desktop.menu_epoch or not getattr(app.desktop,'color_editor_active',False)):
        raise RuntimeError('当前不能开始预览，请等待完成后重新打开菜单')
    snapshot=app.desktop.menu_layer_context
    if snapshot.get('shape_editor',{}).get('live_preview') is not True:
        raise RuntimeError('当前PS使用本地草稿，请确认后一次提交')
    preview=MaskPreview(epoch,args.get('params'))
    preview.owner_hwnd=getattr(app.desktop,'target',None)
    panel=getattr(app.desktop,'panel_context',None)
    preview.panel_hint=dict(panel.current) if panel else None
    target={key:snapshot.get(key) for key in ('session','document_id','layer_ids')}
    shape=snapshot.get('shape_editor',{})
    if preview.paint.get('mask_batch'):
        from .shape_paint import editor_matches
        if not shape.get('mask_batch') or not editor_matches(shape,snapshot):raise ValueError('批量蒙版选择已改变')
        target['active_layer_id']=shape['active_layer_id']
    else:
        if len(target.get('layer_ids') or [])!=1:raise ValueError('预览需要冻结的单选形状')
        target['active_layer_id']=target['layer_ids'][0]
    # Reserve synchronously before starting the worker. Subsequent slider
    # events replace this same session while focus/target checks are pending.
    await app.operation_lock.acquire()
    app._mask_preview=app.desktop.mask_preview=preview
    task=asyncio.create_task(run_preview(app,preview,target))
    app._mask_preview_task=task
    return {'message':'正在预览羽化／密度'}


_FRAME_INTERVAL = .016


async def _wait_for_frame(wake, stopped, preview, deadline):
    # A drag can wake us many times within one frame. Keep the original
    # deadline, but always allow a commit or cancel through immediately.
    while not stopped.is_set():
        remaining = deadline - time.perf_counter()
        if remaining <= 0:
            return
        try:
            await asyncio.wait_for(wake.wait(), remaining)
        except asyncio.TimeoutError:
            return
        wake.clear()
        if preview.phase != 'preview' or getattr(preview,'native_view',False):
            return


def _focus_handoff_pending(front, editor, elapsed, native_view):
    # PS 24 can spend several modal cycles with no foreground during the
    # first field-to-canvas handoff. Never publish during this interval.
    if not front:
        return elapsed < (1.25 if native_view else .080)
    return front in (editor.hwnd, editor.owner) and elapsed < .080


async def run_preview(app, preview, target, editor=None):
    stopped=asyncio.Event()
    publish_wake=asyncio.Event()
    loop=asyncio.get_running_loop()
    set_notifier=getattr(preview,'set_publish_notifier',None)
    if set_notifier:set_notifier(lambda:loop.call_soon_threadsafe(publish_wake.set))
    menu_confirmed=False
    last_progress=None
    focus_lost_at=None
    def publish_frame():
        nonlocal focus_lost_at
        if preview.phase=='preview':
            if editor:alive=editor.in_scope()
            else:alive=app.desktop.visible and app.desktop.menu_epoch==preview.epoch and app.desktop._scope()
            if not alive and editor and (getattr(preview,'native_view',False) or
                                         getattr(preview,'gradient_overlay',False) and not preview.binding):
                # GetForegroundWindow may be null between PS and a dock field.
                # Never publish a new edit while the foreground is unknown.
                now=time.monotonic()
                if focus_lost_at is None:focus_lost_at=now
                front=app.desktop.gui.GetForegroundWindow()
                if _focus_handoff_pending(front, editor, now-focus_lost_at, getattr(preview,'native_view',False)):
                    return
                logging.info('Gradient scope lost, cancelling preview (foreground=%s)',front)
            if not alive:preview.cancel()
            else:focus_lost_at=None
        preview.publish()

    def publish_and_read():
        # Keep the publish and its optional observations on one worker.
        # A progress read cannot invalidate or replay a published write.
        publish_frame()
        receipt=preview.view_receipt() if getattr(preview,'native_view',False) else None
        try:
            progress=preview.progress()
        except Exception:
            logging.exception('Preview feedback unavailable; transaction unchanged')
            progress=None
        return receipt,progress

    async def pump():
        nonlocal last_progress
        while not stopped.is_set():
            # Clear before copying the latest value. Updates arriving during
            # I/O stay signalled for another pass without queuing frames.
            publish_wake.clear()
            deadline = time.perf_counter() + _FRAME_INTERVAL
            try:
                if preview.execution_exited:return
                receipt,progress=await asyncio.to_thread(publish_and_read)
                if receipt and editor:await editor.preview_view(preview,receipt)
                feedback=getattr(app.desktop,'preview_pending_feedback',None)
                if feedback:feedback()
                try:
                    if progress:
                        progress['epoch']=app.desktop.menu_epoch
                        if editor:await editor.preview_progress(preview,progress)
                    if progress and progress!=last_progress:
                        app.desktop.event(progress);last_progress=progress
                except Exception:
                    logging.exception('Preview feedback unavailable; transaction unchanged')
            except Exception:
                # Stop renewing the lease if publication fails. Photoshop owns
                # rollback; a missing final receipt continues to block writes.
                preview.cancel()
                logging.exception('Mask preview publication failed')
                return
            if editor and getattr(preview,'native_view',False) and preview.awaiting_navigation(time.perf_counter()):
                deadline -= _FRAME_INTERVAL - .004
            await _wait_for_frame(publish_wake,stopped,preview,deadline)
    publisher=asyncio.create_task(pump())
    cancelled_before_preview=TaskCancelled('渐变编辑已取消，本次未开始预览')
    try:
        await app.broadcast({'type':'operation','busy':True,'action':'shape.paint'})
        focus = getattr(editor,'require_preview_focus',editor.require_focus) if editor else app.desktop.require_action_focus
        await asyncio.to_thread(focus)
        prepare_guard=getattr(app.desktop,'prepare_preview_input_guard',None)
        if prepare_guard:await asyncio.to_thread(prepare_guard,preview)
        async def before_dispatch(captured):
            if editor:
                if preview.phase=='cancel':raise cancelled_before_preview
                await asyncio.to_thread(editor.require_target,captured)
                if preview.phase=='cancel':raise cancelled_before_preview
                return
            if (app.desktop.menu_epoch!=preview.epoch or preview.phase=='cancel'
                    or not app.desktop.visible and preview.phase!='commit'):
                raise RuntimeError('菜单已关闭，未开始预览')
            await asyncio.to_thread(app.desktop.require_menu_layer_target,'shape.paint',captured)
        result=await app.bridge.execute_shape(preview.paint,before_dispatch=before_dispatch,
                                             frozen_target=target,preview=preview,
                                             **({'focus_guard':focus} if editor else {}))
        app.desktop.layer_context=dict(app.bridge.layer_context)
        if editor:
            await editor.finished(result)
            return
        native=json.loads(result.get('result','{}')) if preview.return_to_menu else {}
        menu_confirmed=bool(preview.return_to_menu and preview.phase=='commit' and native.get('verified') is True
                            and not native.get('cancelled') and not app.bridge.busy)
        if preview.return_to_menu and not menu_confirmed:raise RuntimeError('调整结果未确认，未恢复普通菜单')
        if not menu_confirmed and app.desktop.menu_epoch==preview.epoch and app.desktop.visible:
            await asyncio.to_thread(app.desktop.hide)
        await app.broadcast({'type':'notice','scope':'operation','action':'shape.paint','ok':True,'message':result['message']})
    except Exception as error:
        preview.cancel()
        if error is cancelled_before_preview:
            editor.finish_cancelled(restored=False)
            return
        if editor:
            await editor.failed(error)
        elif app.desktop.menu_epoch==preview.epoch and app.desktop.visible:
            await asyncio.to_thread(app.desktop.hide,restore=False)
        await app.broadcast({'type':'notice','scope':'operation','action':'shape.paint','ok':False,'message':str(error)})
        logging.exception('Mask preview ended with error')
    finally:
        try:
            stopped.set();publish_wake.set();await publisher
            if set_notifier:set_notifier(None)
            host_exited=not app.bridge.busy or await asyncio.to_thread(preview.execution_finished)
            finish_guard=getattr(app.desktop,'finish_preview_input_guard',None)
            if finish_guard:
                pending=getattr(getattr(app.bridge,'transport',None),'pending',None)
                identity=dict(pending.value or {}) if pending else {}
                def verified_terminal():
                    if preview.execution_finished():return True
                    if not identity or pending.value or pending.error:return False
                    try:task=app.bridge.tasks.get(identity['task_id'])
                    except (ValueError,KeyError):return False
                    return (task.get('state') in ('succeeded','failed') and
                        task.get('uxp_request_id')==identity['id'] and task.get('uxp_session')==identity['session'])
                try:
                    await asyncio.to_thread(finish_guard,preview,host_exited,verified_terminal)
                except Exception:logging.exception('Preview input guard release pending; terminal unchanged')
            finish_focus=getattr(app.desktop,'finish_preview_focus',None)
            if finish_focus and host_exited and not editor:
                try:await asyncio.to_thread(finish_focus,preview)
                except Exception:logging.exception('Preview focus feedback failed; terminal unchanged')
            if menu_confirmed and host_exited and app.desktop.menu_epoch==preview.epoch and app.desktop.visible:
                app.desktop.event({'type':'preview.menu.confirmed','epoch':preview.epoch})
        finally:
            try:
                preview.close()
            finally:
                app._mask_preview=app.desktop.mask_preview=None
                if editor:editor.preview=None
                app.operation_lock.release()
        app.desktop.event({'type':'mask.preview','active':False})
        await app.broadcast({'type':'operation','busy':app.bridge.busy})
        requested=getattr(preview,'terminal_requested_at',None)
        published=getattr(preview,'terminal_published_at',None)
        if requested is not None:
            logging.info('Preview terminal timing: %s',{
                'epoch':preview.epoch,'phase':preview.phase,
                'mailbox_ms':None if published is None else round((published-requested)*1000,3),
                'controller_ms':round((time.perf_counter()-requested)*1000,3),
                'execution_exited':host_exited,'busy_remaining':app.bridge.busy})
    return menu_confirmed and host_exited
