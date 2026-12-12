"""Transient cut/move gesture owned by one Photoshop document and desktop session."""
import asyncio
import json
import time

from .layer_context import fresh
from .operation_target import validate_target


CONTEXT_GAP_SECONDS = .3


def ids(value):
    if (not isinstance(value, list) or not 1 <= len(value) <= 512 or
            any(type(i) is not int or i <= 0 for i in value) or len(set(value)) != len(value)):
        raise ValueError('无效的移动图层选择')
    return list(value)


def move_params(value):
    if (not isinstance(value, dict) or set(value) != {'source_ids', 'target_ids', 'placement'} or
            value['placement'] not in ('before', 'after')):
        raise ValueError('无效的图层移动参数')
    return {'source_ids': ids(value['source_ids']), 'target_ids': ids(value['target_ids']), 'placement': value['placement']}


def current_selection(snapshot,target):
    return (isinstance(snapshot,dict) and fresh(snapshot) and
            all(snapshot.get(k)==target[k] for k in ('session','document_id','layer_ids')))


def published_selection_changed(snapshot,target):
    if not isinstance(snapshot,dict) or type(snapshot.get('plugin_time_ms')) not in (int,float) or not fresh(snapshot):
        return False
    session=snapshot.get('session')
    if not isinstance(session,str) or not session:return False
    if session!=target['session']:return True
    document=snapshot.get('document_id')
    layers=snapshot.get('layer_ids')
    if snapshot.get('kind')=='none' and 'document_id' in snapshot and layers==[]:
        return True
    if type(document) is not int or document<=0:return False
    if document!=target['document_id']:return True
    if (not isinstance(layers,list) or not layers or any(type(layer) is not int or layer<=0 for layer in layers)
            or layers!=sorted(set(layers))):return False
    active=snapshot.get('active_layer_id')
    return layers!=target['layer_ids'] or type(active) is int and active in layers and active!=target['active_layer_id']


def selection_key(snapshot):
    return (tuple(snapshot['layer_ids']),snapshot.get('locked'),snapshot.get('background'),snapshot.get('same_parent'))


class LayerMoveManager:
    def __init__(self, app):
        self.app = app
        self.epoch = 0
        self.arming = False
        self.marker = None
        self.marked_at = 0
        self.owner = 0
        self.sources = []
        self.original = self.target = self.view = None
        self.monitor = None
        self.observation_lock = asyncio.Lock()
        self.target_context = None
        self.target_revision = 0
        self.context_gap_deadline = 0.
        self.context_changed = asyncio.Event()

    def emit(self, phase, **values):
        self.app.desktop._send_menu_event({'type': 'layer.move.state', 'phase': phase, 'epoch': self.epoch,
            'owner': self.owner, 'count': len(self.sources), **values})

    def clear(self):
        self.epoch += 1
        self.arming = False
        self.marker = None
        self.emit('idle')
        self.owner = 0
        self.sources = []
        self.original = self.target = self.view = None
        self.target_context = None
        self.end_context_gap()
        self.app.desktop.layer_move_active = False
        self.app.desktop.layer_move_binding = (0,0)
        self.app.desktop.layer_move_wake = None
        self.app.desktop._native_config()

    def before_action(self, action):
        # A key release from the original chord is not a second operation.
        if action in ('cutMove','layer.move.execute','layer.move.cancel','hold_release','hold_cancel',
                      'hold_pin','hide','dismiss','selectAbove','selectBelow','extendAbove','extendBelow'):
            return
        if self.owner or self.arming:
            self.clear()

    def interrupted(self, snapshot):
        return (self.marker is not None and isinstance(snapshot,dict) and
                snapshot.get('session')==self.original['session'] and 'move_marker' in snapshot and
                snapshot.get('plugin_time_ms',0)>=self.marked_at and snapshot['move_marker']!=self.marker)

    def end_context_gap(self):
        if self.context_gap_deadline:
            self.context_gap_deadline = 0.
            self.context_changed.set()
            self.context_changed = asyncio.Event()

    def retire_target(self):
        self.target_revision += 1
        self.target = self.view = self.target_context = None
        self.end_context_gap()
        self.emit('waiting')

    def is_context_gap(self, snapshot):
        target,desk=self.target,self.app.desktop
        return (target is not None and self.target_context is not None and desk.target==self.owner and
                desk.photoshop_foreground and not desk.photoshop_absent and not desk.visible and desk.settings['enabled'] and
                isinstance(snapshot,dict) and snapshot.get('kind')=='unknown' and snapshot.get('layer_ids')==[] and
                snapshot.get('session') in (None,target['session']) and
                snapshot.get('document_id') in (None,target['document_id']) and
                snapshot.get('active_layer_id') in (None,target['active_layer_id']) and
                not snapshot.get('locked') and not snapshot.get('background') and
                snapshot.get('same_parent',self.target_context[3])==self.target_context[3])

    def keep_target_during_gap(self, snapshot):
        if not self.is_context_gap(snapshot):return False
        now=time.monotonic()
        if not self.context_gap_deadline:self.context_gap_deadline=now+CONTEXT_GAP_SECONDS
        return now<self.context_gap_deadline

    def matches_displayed_target(self, snapshot, target):
        return (current_selection(snapshot,target) and not published_selection_changed(snapshot,target) and
                selection_key(snapshot)==self.target_context)

    def captured_choice(self, choice, owner):
        if not isinstance(choice,dict):return False
        native=choice.get('native')
        fields=('root','focus','layout','pid','thread','down','observed','up')
        if (not isinstance(native,dict) or set(native)!=set(fields) or
                any(type(native[key]) is not int or native[key]<=0 for key in fields) or
                any(type(choice.get(key)) is not int or choice[key]<=0 for key in ('hwnd','pressed','released'))):
            return False
        if (native['root']!=owner or
                choice['pressed']>=choice['released'] or
                not native['down']<=choice['pressed']<=native['observed']<=native['up']<=choice['released'] or
                choice['released']-native['down']>200):
            return False
        desk=self.app.desktop
        tick=getattr(desk.input_focus,'tick',None)
        return (callable(tick) and 0<=tick()-choice['released']<=200 and
                desk.layer_move_choice_window(choice['hwnd'],owner))

    @staticmethod
    def choice_matches_ticket(choice, ticket):
        # The existing input guard supplies the live identity even when it did
        # not have to consume the native proof to establish non-input focus.
        identity, scope = ticket[:2]
        native = choice['native']
        root,pid,_,thread = scope[2]
        return (root,identity['focus'],scope[3],pid,thread)==tuple(
            native[key] for key in ('root','focus','layout','pid','thread'))

    async def wait_for_target_context(self, target, unchanged, deadline):
        desk=self.app.desktop
        while unchanged() and desk.target==self.owner and desk.photoshop_foreground and time.monotonic()<deadline:
            wake=self.context_changed
            snapshot=desk.layer_context
            if self.matches_displayed_target(snapshot,target):return True
            if not self.is_context_gap(snapshot):return False
            try:
                await asyncio.wait_for(wake.wait(),max(0.,deadline-time.monotonic()))
            except asyncio.TimeoutError:
                return False
        return False

    def ensure_idle(self):
        app = self.app
        app.require_uxp_enabled()
        if (app.updating or app.closing or app.photoshop_launcher.active or app.stability.active or
                app.operation_lock.locked() or app.bridge.busy or getattr(app.bridge, '_queue', [])):
            raise RuntimeError('正在执行其他操作，请稍后再试')

    def workspace(self):
        desk = self.app.desktop
        owner = desk.clipboard_workspace()
        if not desk.visible:
            desk.require_layer_frame()
        elif desk.menu_tools_active or desk.color_editor_active:
            raise RuntimeError('请先退出编辑')
        return owner

    async def inspect(self, query):
        self.ensure_idle()
        async with self.app.operation_lock:
            response = await asyncio.to_thread(self.app.bridge.transport.call, 'inspect', layer_move=query)
            return response['layer_move']

    async def mark(self):
        snapshot = self.app.desktop.layer_context
        expected = None
        if isinstance(snapshot, dict) and fresh(snapshot) and snapshot.get('layer_ids'):
            expected = (snapshot.get('session'), snapshot.get('document_id'), tuple(snapshot['layer_ids']))
        # A new shortcut supersedes the old marker even when its target is
        # being inspected. Let that read exit before binding the new selection.
        self.clear()
        epoch = self.epoch
        self.arming = True
        try:
            await self._arm(epoch,expected)
        finally:
            if self.epoch==epoch:self.arming=False

    async def _arm(self,epoch,expected):
        async with self.observation_lock:
            if epoch != self.epoch:return
            self.ensure_idle()
            # The prefix may have queued a menu open/pin on another executor thread.
            # Finish that transition before taking the focus ticket. Host reads do
            # not hold the panel lock.
            async with self.app.panel_lock:
                if epoch != self.epoch:return
                ticket = await asyncio.to_thread(self.app.desktop.layer_move_mark_workspace)
            if epoch != self.epoch:return
            if expected is None:
                initial = await self.inspect({'mode':'mark'})
                if epoch != self.epoch or initial.get('cancelled'):return
                first = initial['target']
                validate_target(first)
                expected = (first['session'],first['document_id'],tuple(first['layer_ids']))
            view = await self.inspect({'mode': 'mark'})
            if epoch != self.epoch or view.get('cancelled'):return
            await asyncio.to_thread(self.app.desktop.layer_move_mark_workspace, ticket)
            if epoch != self.epoch:return
            self.ensure_idle()
            target = view['target']
            validate_target(target)
            if expected != (target['session'], target['document_id'], tuple(target['layer_ids'])):
                raise RuntimeError('标记期间选区已改变，请重新按快捷键')
            self.sources = ids(view['source_ids'])
            self.marker=view.get('marker')
            self.marked_at=view.get('marked_at_ms',0)
            self.owner, self.original = ticket[0], target
            selected = len(target['layer_ids'])
            self.emit('waiting', source_count=selected,
                      source_name=view.get('target_name','') if selected==1 else '')
            wake = asyncio.Event()
            loop = asyncio.get_running_loop()
            self.app.desktop.layer_move_wake = lambda: loop.call_soon_threadsafe(wake.set)
            self.app.desktop.layer_move_binding = (self.owner,epoch)
            self.app.desktop.layer_move_active = True
            self.app.desktop._native_config()
            self.monitor = asyncio.create_task(self.watch(epoch,wake))

    def publish_target(self, view):
        if self.original is None:return
        target = view['target']
        validate_target(target)
        if (target['session'], target['document_id']) != (self.original['session'], self.original['document_id']):
            self.clear()
            return
        self.end_context_gap()
        self.target_revision += 1
        self.target, self.view = target, view
        if target['layer_ids'] == self.original['layer_ids'] or set(target['layer_ids']) == set(self.sources):
            self.retire_target()
        else:
            snapshot=self.app.desktop.layer_context
            self.target_context=selection_key(snapshot) if current_selection(snapshot,target) else None
            self.emit('target', target_ids=target['layer_ids'], target_name=view['target_name'],
                can_before=view['can_before'], can_after=view['can_after'],
                reason_before=view['reason_before'], reason_after=view['reason_after'])

    async def watch(self, epoch, wake=None):
        previous = None
        raced_snapshot = None
        missing_since = None
        while self.epoch == epoch and not self.app.closing:
            delay=.12
            if self.context_gap_deadline:
                delay=min(delay,max(0.,self.context_gap_deadline-time.monotonic()))
            if wake is None:
                await asyncio.sleep(delay)
            else:
                # The desktop monitor publishes on filesystem changes. Keep a
                # timer for expiry, foreground changes and absent publications.
                try:
                    await asyncio.wait_for(wake.wait(),delay)
                except asyncio.TimeoutError:
                    pass
                wake.clear()
            if self.epoch != epoch:return
            desk = self.app.desktop
            if (not desk.settings['enabled'] or desk.photoshop_absent or not desk.photoshop_foreground or
                    desk.visible is True or self.interrupted(desk.layer_context)):
                self.clear()
                return
            snapshot = desk.layer_context
            session = snapshot.get('session') if isinstance(snapshot, dict) and fresh(snapshot) else None
            document = snapshot.get('document_id') if session else None
            has_document = type(document) is int and document > 0
            if session and (session != self.original['session'] or
                            has_document and document != self.original['document_id']):
                self.clear()
                return
            # Absence of a published selection is not a new Photoshop target.
            # Keep the already-verified UI for a short gap, never use it as write proof.
            if self.keep_target_during_gap(snapshot):
                if missing_since is None:missing_since = time.monotonic()
                continue
            if self.context_gap_deadline:
                if (self.matches_displayed_target(snapshot,self.target) and desk.target==self.owner and
                        time.monotonic()<self.context_gap_deadline):
                    self.end_context_gap()
                else:
                    self.retire_target()
                    previous = None
            if not has_document:
                if missing_since is None:missing_since = time.monotonic()
                if self.target is not None:
                    self.retire_target()
                    previous = None
                if time.monotonic() - missing_since > 2:
                    self.clear()
                    return
                continue
            missing_since = None
            key = selection_key(snapshot)
            if key == previous and self.target is not None:continue
            if self.target is not None:
                self.retire_target()
            if not key[0] or list(key[0])==self.original['layer_ids'] or set(key[0])==set(self.sources):
                previous = key
                continue
            if raced_snapshot==(key,snapshot['plugin_time_ms']):continue
            if self.app.operation_lock.locked() or self.app.bridge.busy:continue
            try:
                async with self.observation_lock:
                    if self.epoch != epoch:return
                    view = await self.inspect({'mode': 'target', 'session': self.original['session'],
                        'document_id': self.original['document_id'], 'source_ids': self.sources,
                        **({'marker':self.marker} if self.marker else {})})
                if self.epoch != epoch:return
                if (view.get('changed_document') or view.get('cancelled') or
                        self.marker and view.get('marker')!=self.marker or self.interrupted(desk.layer_context)):
                    self.clear()
                    return
                if view.get('changed_selection') is True:
                    # A completed read saw the user navigate while Photoshop walked the tree.
                    # Wait for a new host observation before independently inspecting its target.
                    raced_snapshot=(key,snapshot['plugin_time_ms'])
                    continue
                if (not current_selection(desk.layer_context,view['target']) or
                        tuple(view['target']['layer_ids'])!=key[0] or not desk.photoshop_foreground):
                    continue
                self.publish_target(view)
                previous = key
            except Exception as error:
                if self.epoch == epoch:
                    owner = self.owner
                    self.clear()
                    await asyncio.to_thread(desk.clipboard_feedback, owner, str(error))
                return

    async def execute(self, click, menu_epoch=None):
        target = self.target
        if (not target or not self.view or not isinstance(click, dict) or click.get('epoch') != self.epoch or
                click.get('target_ids') != target['layer_ids']):
            return
        placement = click.get('placement')
        params = move_params({'source_ids': self.sources, 'target_ids': target['layer_ids'], 'placement': placement})
        if self.view.get('can_' + placement) is not True:
            raise RuntimeError(self.view['reason_' + placement])
        self.ensure_idle()
        if self.observation_lock.locked():raise RuntimeError('正在核对图层移动目标，请稍后再试')
        desk = self.app.desktop
        if desk.visible or not desk.photoshop_foreground or self.interrupted(desk.layer_context):
            self.clear()
            return
        owner, epoch, visible = self.owner, self.epoch, desk.visible
        shown, sources = self.target_revision, tuple(self.sources)
        if menu_epoch is None:menu_epoch=desk.menu_epoch

        def unchanged():
            return (epoch==self.epoch and self.target==target and desk.menu_epoch==menu_epoch and desk.visible==visible and
                    (not deadline or owner==self.owner and self.target_revision==shown and tuple(self.sources)==sources))

        def current():
            if not unchanged():return False
            snapshot=desk.layer_context
            if not current_selection(snapshot,target) or deadline and not self.matches_displayed_target(snapshot,target):
                self.retire_target()
                return False
            return True

        ticket=None
        choice=click.get('choice')
        deadline=0.
        async with self.observation_lock:
            snapshot=desk.layer_context
            if not unchanged():return
            if self.keep_target_during_gap(snapshot):
                if not self.captured_choice(choice,owner):return
                deadline=self.context_gap_deadline
            elif self.context_gap_deadline and (time.monotonic()>=self.context_gap_deadline or
                    not self.matches_displayed_target(snapshot,target)):
                self.retire_target()
                return
            elif not current():return
            if visible:
                if owner!=await asyncio.to_thread(self.workspace):return
            else:
                ticket=await asyncio.to_thread(desk.layer_move_click_workspace,owner,menu_epoch,choice=choice)
        if deadline and (not self.choice_matches_ticket(choice,ticket) or
                not await self.wait_for_target_context(target,unchanged,deadline)):
            return
        if not current():return
        self.ensure_idle()
        async with self.app.operation_lock:
            async def require_workspace():
                if ticket is not None:
                    await asyncio.to_thread(desk.layer_move_click_workspace,owner,menu_epoch,ticket)
                elif owner!=await asyncio.to_thread(self.workspace):
                    raise RuntimeError('移动前 Photoshop 窗口已改变')
            await require_workspace()
            if not current():return
            if self.interrupted(desk.layer_context):
                self.clear()
                return
            destination={**target,'move_marker':self.marker} if self.marker else target
            self.clear()
            dispatch_epoch=self.epoch
            async def guard(bound):
                await require_workspace()
                if self.epoch!=dispatch_epoch or desk.menu_epoch!=menu_epoch or desk.visible!=visible:
                    raise RuntimeError('移动前菜单或目标选区已改变')
                # Busy may expire or clear the public selection cache. Require
                # the live capture, and reject a fresh observation that disagrees.
                if validate_target(bound)!=validate_target(target) or bound.get('session')!=target['session']:
                    raise RuntimeError('移动前捕获的文档或图层选区已改变')
                if published_selection_changed(desk.layer_context,target):
                    raise RuntimeError('移动前菜单或目标选区已改变')
            result = await self.app.bridge.execute_layer_move(destination, params, guard)
            value = json.loads(result['result'])
            if value.get('verified') is not True:raise RuntimeError('移动结果未核验')
        message = ('图层已在目标位置' if value.get('unchanged') else
            f"已将 {value['count']} 个图层移到目标{'上方' if placement == 'before' else '下方'}")
        await asyncio.to_thread(self.app.desktop.clipboard_feedback, owner, message)
