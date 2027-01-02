"""PS-thread IME association lease; keyboard layouts and conversion modes stay intact."""
import ctypes
from ctypes import wintypes as W
import os
import secrets
import hashlib
import time
from .paths import resource_root,runtime_dir


class PolicyReadTimeout(TimeoutError):
    """Only a live focus policy's read-only status query exceeded its budget."""
    winerror=1460


def _context_library(cache, content):
    """Bound hook module paths across upgrades, including a live PS update."""
    from .filter_install import plain_path
    marker=cache/'primary.slot'
    plain_path(marker)
    primary='primary'
    if marker.exists():
        # Offline migration can reserve a previously registered cache path.
        # Only accept a local digest with its original DLL archived intact.
        primary=marker.read_text('ascii')
        if len(primary)!=64 or any(c not in '0123456789abcdef' for c in primary):
            raise RuntimeError('PS输入保护组件缓存标识无效')
        archive=cache/primary/'original.dll'
        plain_path(archive)
        if hashlib.sha256(archive.read_bytes()).hexdigest()!=primary:
            raise RuntimeError('PS输入保护组件原始缓存校验失败')
    # PS can retain both prior images across two normal service shutdowns.
    # Reuse a bounded set of paths (Windows hook registration is path-sensitive).
    slots=[cache/name/'InputContext.dll' for name in (primary,'secondary','tertiary')]
    # A migrated installation can also reuse the standard primary location
    # when PS has pinned all the legacy images. Keep the archive immutable.
    if primary!='primary':
        slots.append(cache/'primary'/'InputContext.dll')
        # On migrated installations PS can pin the archive path plus every
        # legacy image until exit. Keep two fixed slots for a live handoff.
        slots.extend(cache/name/'InputContext.dll' for name in ('handoff','reserve'))
    else:
        # Long-running PS sessions retain mapped images across service
        # changes. Reuse free paths first, with a fixed upper bound of eight.
        slots.extend(cache/name/'InputContext.dll' for name in
                     ('quaternary','live-1','live-2','live-3','live-4'))
    for library in slots:
        plain_path(library)
        if library.exists() and library.read_bytes()==content:
            return library
    for library in slots:
        library.parent.mkdir(parents=True,exist_ok=True)
        temporary=library.with_suffix('.'+secrets.token_hex(12)+'.tmp')
        with temporary.open('xb') as stream:
            stream.write(content)
        try:
            os.replace(temporary,library)
        except PermissionError as exc:
            # Windows keeps the previous image mapped while PS is running.
            if library!=slots[-1] and getattr(exc,'winerror',None) in (5,32):
                continue
            raise
        finally:
            temporary.unlink(missing_ok=True)
        if library.read_bytes()!=content:
            raise RuntimeError('PS输入保护组件校验失败')
        return library


class NativeImeContext:
    def __init__(self,user,frame_host=None):
        self.user=user;self.hooks={};self.extra_hooks={};self.controls={};self.library=None
        self.library_retry_at=0;self.thread_check_at=0
        self.frame_host=frame_host;self.frame_bindings={};self.frame_rejected={}
        self.user.RegisterWindowMessageW.argtypes=[W.LPCWSTR];self.user.RegisterWindowMessageW.restype=W.UINT
        self.user.GetPropW.argtypes=[W.HWND,W.LPCWSTR];self.user.GetPropW.restype=W.HANDLE
        self.user.SetWindowsHookExW.argtypes=[ctypes.c_int,ctypes.c_void_p,W.HINSTANCE,W.DWORD];self.user.SetWindowsHookExW.restype=W.HANDLE
        self.user.UnhookWindowsHookEx.argtypes=[W.HANDLE]
        self.attach=self.user.RegisterWindowMessageW('PhotoshopMenu.InputContext.Attach.v1')
        self.message=self.user.RegisterWindowMessageW('PhotoshopMenu.InputContext.Control.v1')
        if not self.attach or not self.message:raise OSError('Cannot register IME context protocol')

    def retire_exited_hooks(self,current):
        from .input_language import process_exited
        for identity in tuple(self.hooks):
            if identity==current or not process_exited(identity):continue
            remaining=[]
            for hook in self.hooks[identity]:
                if not self.user.UnhookWindowsHookEx(hook) and ctypes.get_last_error()!=1404:remaining.append(hook)
            if remaining:
                self.hooks[identity]=tuple(remaining)
            else:
                del self.hooks[identity]
                for extra in self.extra_hooks.pop(identity,{}).values():
                    self.user.UnhookWindowsHookEx(extra)
                window=self.controls.pop(identity,None)
                self.frame_bindings.pop(window,None);self.frame_rejected.pop(window,None)

    def sync_extra_threads(self, identity):
        """Observe additional PS UI threads and guard verified workspace Tab."""
        if self.library is None:return 0
        import win32gui,win32process
        main_thread,pid=identity[3],identity[1]
        attached=self.extra_hooks.setdefault(identity,{})
        threads=set()
        def _collect(hwnd,_):
            try:
                if not win32gui.IsWindowVisible(hwnd):return True
                tid,wpid=win32process.GetWindowThreadProcessId(hwnd)
                if wpid==pid and tid and tid!=main_thread:threads.add(tid)
            except Exception:
                pass
            return True
        try:win32gui.EnumWindows(_collect,None)
        except Exception:return len(attached)
        for tid in tuple(attached):
            if tid not in threads:
                if self.user.UnhookWindowsHookEx(attached[tid]) or ctypes.get_last_error()==1404:
                    del attached[tid]
        for tid in threads:
            if tid in attached:continue
            q=self.user.SetWindowsHookExW(3,ctypes.cast(self.library.InputContextQueueHook,ctypes.c_void_p),self.library._handle,tid)
            if q:attached[tid]=q
        return len(attached)

    def control(self,sample):
        import win32gui,win32process
        root=sample['root'];thread,pid=sample['identity'][3],sample['identity'][1]
        identity=tuple(sample['identity'])
        if not thread or not pid or not root or identity[0]!=root:
            raise RuntimeError('PS 输入线程身份无效')
        window=self.controls.get(identity)
        if window and win32gui.IsWindow(window) and win32gui.GetClassName(window)=='PhotoshopMenu.InputContext.v1' and list(win32process.GetWindowThreadProcessId(window))==[thread,pid]:
            if sample.get('state')=='outside':return window
            if (self.user.GetPropW(window,'PhotoshopMenu.InputContext.Owner.v1')==os.getpid() and
                    self.user.GetPropW(root,'PhotoshopMenu.InputContext.Window.v1')==window):
                if time.monotonic()>=self.thread_check_at:
                    self.thread_check_at=time.monotonic()+5
                    self.sync_extra_threads(identity)
                return window
        if sample.get('state')=='outside':return None
        # Both sent focus notifications and queued input stay in the PS UI thread.
        if self.library is None:
            if time.monotonic()<self.library_retry_at:
                raise RuntimeError('PS输入保护组件被占用或拒绝访问，稍后自动重试')
            content=(resource_root()/'native/InputContext.dll').read_bytes()
            try:
                library=_context_library(runtime_dir()/'input-context',content)
            except PermissionError:
                self.library_retry_at=time.monotonic()+5
                raise
            self.library=ctypes.WinDLL(str(library))
        if identity not in self.hooks:
            self.retire_exited_hooks(identity)
            hook=self.user.SetWindowsHookExW(4,ctypes.cast(self.library.InputContextHook,ctypes.c_void_p),self.library._handle,thread)
            if not hook:raise ctypes.WinError(ctypes.get_last_error())
            queued=self.user.SetWindowsHookExW(3,ctypes.cast(self.library.InputContextQueueHook,ctypes.c_void_p),self.library._handle,thread)
            if not queued:
                error=ctypes.get_last_error();self.user.UnhookWindowsHookEx(hook);raise ctypes.WinError(error)
            self.hooks[identity]=(hook,queued)
            # WH_KEYBOARD is thread-local, never a desktop-wide registration.
            # Keep the queue fallback and IME protection on unsupported hosts.
            keyboard=self.user.SetWindowsHookExW(2,ctypes.cast(self.library.InputContextTabHook,ctypes.c_void_p),self.library._handle,thread)
            if keyboard:self.hooks[identity]+=(keyboard,)
        nonce=secrets.randbelow(0x7ffffffe)+1
        win32gui.SendMessageTimeout(root,self.attach,os.getpid(),nonce,2,200)
        window=self.user.GetPropW(root,'PhotoshopMenu.InputContext.Window.v1')
        if not window or not win32gui.IsWindow(window) or win32gui.GetClassName(window)!='PhotoshopMenu.InputContext.v1' or list(win32process.GetWindowThreadProcessId(window))!=[thread,pid] or self.user.GetPropW(window,'PhotoshopMenu.InputContext.Owner.v1')!=os.getpid():raise RuntimeError('PS线程内输入保护未就绪或由另一服务持有')
        self.controls[identity]=window
        self.thread_check_at=time.monotonic()+5
        self.sync_extra_threads(identity)
        return window

    def command(self,window,operation,focus,timeout=1000):
        import win32gui
        nonce=self.user.GetPropW(window,'PhotoshopMenu.InputContext.Nonce.v1')
        if not nonce:raise RuntimeError('PS输入保护身份已失效')
        return win32gui.SendMessageTimeout(window,self.message,(nonce<<8)|operation,focus,2,timeout)[1]

    def sync_frame_binding(self,window,root=None):
        host=self.frame_host()
        def published():
            actual=self.user.GetPropW(window,'PhotoshopMenu.FrameKey.Host.v1') or 0
            if actual and (self.user.GetPropW(window,'PhotoshopMenu.Tab.EditHost.v2')!=actual or
                           (root and self.user.GetPropW(window,'PhotoshopMenu.FrameKey.Root.v1')!=root) or
                           self.user.GetPropW(actual,'PhotoshopMenu.FrameKey.Owner.v1')!=os.getpid()):
                return None
            return actual
        previous=self.frame_bindings.get(window)
        actual=published()
        if isinstance(previous,tuple):
            wanted=previous[1]
            if actual!=wanted:return 'pending'
            previous=self.frame_bindings[window]=wanted
        if previous==actual==host:
            self.frame_rejected.pop(window,None)
            return 'confirmed' if host else 'detached'
        rejected,retry=self.frame_rejected.get(window,(None,0))
        if rejected==host and time.monotonic()<retry:return 'rejected'
        self.frame_bindings[window]=('pending',host)
        try:self.command(window,9,host)
        except Exception:return 'pending'
        actual=published()
        self.frame_bindings[window]=actual
        if actual!=host:
            self.frame_rejected[window]=(host,time.monotonic()+1)
            return 'rejected'
        self.frame_rejected.pop(window,None)
        return 'confirmed' if host else 'detached'

    def bind_shortcuts(self,sample):
        value={**sample,'ime':None,'ime_open':None}
        if not sample.get('root'):return value
        window=self.control(sample)
        if not window:return value
        if getattr(self,'frame_host',None):
            value['frame_binding']=self.sync_frame_binding(window,sample['root'])
        identity=tuple(sample['identity'])
        value['second_channel_threads']=1+len(self.extra_hooks.get(identity,{}))
        value['tab_keyboard_hook']=len(self.hooks.get(identity,()))==3
        wheel=self.user.GetPropW(window,'PhotoshopMenu.InputContext.Wheel.v1') or 0
        if wheel:
            value['last_wheel']={'tick_ms':wheel>>3,'alt':bool(wheel&1),
                                 'left_alt':bool(wheel&2),'right_alt':bool(wheel&4)}
        value['ime']=window
        return value

    def read(self,sample,*,monitor=False):
        value=self.bind_shortcuts(sample)
        window=value['ime']
        if not window:return value
        if monitor:
            # Leave time for the next first-key observation (200 ms window).
            # Attachment, policy changes and lease recovery keep their own budgets.
            try:status=self.command(window,1,sample['focus'],timeout=100)
            except Exception as error:
                if getattr(error,'winerror',None)!=1460:raise
                raise PolicyReadTimeout('PS 输入状态只读查询超时') from error
        else:
            status=self.command(window,1,sample['focus'])
        if not status&1 or status&8:raise RuntimeError('PS输入上下文恢复待核对')
        tick=self.user.GetPropW(window,'PhotoshopMenu.InputContext.PolicyTick.v1') or 0
        if status>>32&1 or status>>36&1:
            value['canvas_entry_wall_ms']=self.user.GetPropW(window,'PhotoshopMenu.InputContext.Canvas.EntryWallMs.v1') or 0
        value.update(ime=window,ime_open=int(bool(status&4)),native_restored=bool(status&16),tsf_disabled=bool(status&32),native_events=bool(status&64),
                     native_menu_held=bool(status&128),context_nonce=self.user.GetPropW(window,'PhotoshopMenu.InputContext.Nonce.v1'),
                     context_revision=self.user.GetPropW(window,'PhotoshopMenu.InputContext.Revision.v1') or 0,
                     focus_policy=bool(status&0x100),policy_residual=bool(status&0x200),
                     policy_windows=(status>>16)&0xff,policy_reason=(status>>24)&0xff,policy_tick=tick,
                     canvas_text_editing=bool(status>>32&1),type_tool_active=bool(status>>33&1),
                     type_tool_known=bool(status>>34&1),canvas_composition=bool(status>>35&1),
                     canvas_entry_pending=bool(status>>36&1),policy_himc_null=bool(status>>40&1),
                     tsf_state=('NotDisabled','DisabledVerified','NoTsfContext','unknown')[(status>>38)&3])
        return value

    def set_canvas_tool(self,window,active,observed_at_ms):
        import win32gui
        nonce=self.user.GetPropW(window,'PhotoshopMenu.InputContext.Nonce.v1')
        if not nonce:raise RuntimeError('PS输入保护身份已失效')
        status=win32gui.SendMessageTimeout(window,self.message,(nonce<<8)|13,(int(observed_at_ms)<<1)|int(active),2,250)[1]
        if type(status) is not int or not status&1:raise RuntimeError('工具状态推送未确认')
        return status

    def canvas_correct(self,window,enter,stamp_ms):
        import win32gui
        nonce=self.user.GetPropW(window,'PhotoshopMenu.InputContext.Nonce.v1')
        if not nonce:raise RuntimeError('PS输入保护身份已失效')
        packed=(int(stamp_ms)<<1)|(1 if enter else 0)
        status=win32gui.SendMessageTimeout(window,self.message,(nonce<<8)|8,packed,2,250)[1]
        if type(status) is not int or not status&1:raise RuntimeError('画布文字校正未确认')
        return status

    def canvas_diagnostics(self,window,status,focus):
        import win32gui
        if type(status) is not int or not status&1:return {'available':False}
        def prop(name):
            value=self.user.GetPropW(window,name) or 0
            return int(value)
        row={'available':True,'canvas_text_editing':bool(status>>32&1),'type_tool_active':bool(status>>33&1),
             'type_tool_known':bool(status>>34&1),'composition_active':bool(status>>35&1),
             'entry_pending':bool(status>>36&1),
             'profile_events_subscribed':bool(status>>37&1),
             'entry_tick_ms':prop('PhotoshopMenu.InputContext.Canvas.EntryTick.v1'),
             'entry_trigger':prop('PhotoshopMenu.InputContext.Canvas.EntryTrigger.v1'),
             'exit_tick_ms':prop('PhotoshopMenu.InputContext.Canvas.ExitTick.v1'),
             'exit_trigger':prop('PhotoshopMenu.InputContext.Canvas.ExitTrigger.v1'),
             'corrections':prop('PhotoshopMenu.InputContext.Canvas.Corrections.v1'),
             'epoch':prop('PhotoshopMenu.InputContext.Canvas.Epoch.v1'),
             'focus':focus}
        count=prop('PhotoshopMenu.InputContext.PolicyTrace.Count.v1')
        row['policy_trace_count']=count
        row['policy_trace']=[]
        head=max(0,count-20)%20
        for offset in range(min(count,20)):
            index=(head+offset)%20
            packed=prop('PhotoshopMenu.InputContext.PolicyTrace.%d.v1'%index)
            if not packed:continue
            event={'tick_ms':packed>>24,'window_kind':(packed>>20)&0xf,'reason':(packed>>8)&0xff,'action':packed&0xff}
            details=prop('PhotoshopMenu.InputContext.PolicyTraceDetail.%d.v1'%index)
            if details&1:
                states=('NotDisabled','DisabledVerified','NoTsfContext','unknown')
                event.update(tsf_state=states[(details>>1)&3],tsf_sinks_advised=(details>>3)&15,
                             openclose_val=((details>>7)&3)-1,canvas_editing_reason=(details>>9)&15,
                             composition_healed=bool(details>>13&1),focus_class_hash=(details>>16)&0xffffffff,
                             invalidated_contexts=(details>>48)&0xff)
            row['policy_trace'].append(event)
        return row

    def set_policy(self,window,enabled):
        import win32gui
        nonce=self.user.GetPropW(window,'PhotoshopMenu.InputContext.Nonce.v1')
        if not nonce:raise RuntimeError('PS输入保护身份已失效')
        return win32gui.SendMessageTimeout(window,self.message,(nonce<<8)|5,1 if enabled else 0,2,1000)[1]

    def policy_state(self,window,status):
        """Describe the native focus-policy reply without mutating it."""
        if type(status) is not int:return {'focus_policy':False,'policy_windows':0,'policy_reason':0,'policy_residual':True}
        tick=self.user.GetPropW(window,'PhotoshopMenu.InputContext.PolicyTick.v1') or 0
        return {'focus_policy':bool(status&0x100),'policy_windows':(status>>16)&0xff,
                'policy_reason':(status>>24)&0xff,'policy_residual':bool(status&0x200),'policy_tick':tick}

    def renew(self,owned,sample):
        if (sample.get('state')=='non-input' and sample.get('identity')==owned['identity'] and sample.get('layout')==owned['layout'] and
            sample.get('ime')==owned['ime'] and sample.get('focus')==owned['focus'] and sample.get('context_nonce')==owned['context_nonce']):
            self.command(owned['ime'],4,owned['focus'])

    def send(self,request):
        if self.user.GetPropW(request['ime'],'PhotoshopMenu.InputContext.Nonce.v1')!=request['context_nonce']:raise RuntimeError('PS输入保护会话已变化；保留原记录')
        status=self.command(request['ime'],2 if request['wanted']==0 else 3,request['focus'])
        if request['wanted']==0 and status&1 and status&8 and not status&2:return {'rejected':True}
        if not status&1 or status&8:return None
        if request['wanted']==0 and status&2 and not status&4:return {**request,'ime_open':0,'tsf_disabled':bool(status&32),'state':'non-input'}
        if request['wanted']==1 and not status&2 and status&4:return {**request,'ime_open':1,'tsf_disabled':False,'state':'input' if request['input_restore'] else 'outside'}

    def observe_owned(self,owned):
        from .input_method import ImeContext
        self.controls[tuple(owned['identity'])]=owned['ime']
        return ImeContext.observe_owned(self,owned)

    def close(self):
        import win32gui,win32process
        for identity,window in self.controls.items():
            if (win32gui.IsWindow(window) and win32gui.GetClassName(window)=='PhotoshopMenu.InputContext.v1' and
                    list(win32process.GetWindowThreadProcessId(window))==[identity[3],identity[1]] and
                    self.user.GetPropW(window,'PhotoshopMenu.InputContext.Owner.v1')==os.getpid()):
                try:self.command(window,12,0,timeout=250)
                except Exception:pass  # The owner's timer retains responsibility for cleanup.
        for hooks in self.hooks.values():
            for hook in hooks:self.user.UnhookWindowsHookEx(hook)
        for extra in self.extra_hooks.values():
            for hook in extra.values():self.user.UnhookWindowsHookEx(hook)
        self.extra_hooks.clear()
        self.hooks.clear()
