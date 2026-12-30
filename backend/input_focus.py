"""Read-only text-input guard, independent of IME ownership and recovery."""
import ctypes
import os
import time
from .input_language import InputLanguage
from .input_accessibility import FocusAccessibility,control_state,CONTAINERS,type_tool
from .wall_clock import wall_time_ms


def blocks_input_recovery(report,*,require_observation=False):
    """Veto a fallback shortcut without issuing requests on the input path."""
    canvas=('canvas_text_editing','canvas_entry_pending','composition_busy')
    if report.get('legacy_pending') and report.get('legacy_scope')!='original-process-exited':
        return True
    if any(report.get(k) for k in (*canvas,'pending','policy_residual','error_type')):
        return True
    return (require_observation and report.get('state')!='disabled' and
            (report.get('state') in ('outside','input') or
             any(report.get(k) is not False for k in canvas)))


class InputFocus(InputLanguage):
    def __init__(self,desktop):
        super().__init__(desktop)
        self.accessibility_snapshot=None
        self.native_epoch=0
        self.current={'state':'unknown','root':0,'focus':0,'epoch':0}
        self.thread.name='photoshop-input-focus'
        self.refresh_serial=0
        self.menu_origin=None
        self.layer_move_origin=None
        self.mouse_focus=None
        self.last_choice_release=0
        self.mark_probe=None
        self.verification=None
        self.report={'state':'unknown','tool_reads':0}

    def publish_accessibility(self,key,row,serial):
        with self.lock:
            if self.serial==serial:self.accessibility_snapshot=(key,time.monotonic(),dict(row),serial)

    def cached_accessibility(self,key):
        with self.lock:
            snap=self.accessibility_snapshot
            if snap and key==snap[0] and self.serial==snap[3] and time.monotonic()-snap[1]<=.08:return dict(snap[2])
        return {}

    def shortcut_context(self):
        with self.lock:return dict(self.current)

    @staticmethod
    def layer_move_scope(native):
        return tuple(native.get('identity',[])),native.get('focus'),native.get('layout')

    def layer_move_ime_stamp(self,native):
        """Read an existing IME identity without attaching or messaging its thread."""
        ime=getattr(self.desktop,'input_language',None)
        if ime is None:return None
        serial=ime.snapshot()[0]
        report=dict(ime.report)
        if ime.policy.pending or ime.legacy or blocks_input_recovery(report):
            return None
        if not ime.enabled():return serial,False
        import win32process
        get=self.user.GetPropW
        hwnd=get(native['root'],'PhotoshopMenu.InputContext.Window.v1')
        if (not hwnd or tuple(win32process.GetWindowThreadProcessId(hwnd))!=(native['identity'][3],native['pid']) or
                get(hwnd,'PhotoshopMenu.InputContext.Owner.v1')!=os.getpid()):return None
        nonce=get(hwnd,'PhotoshopMenu.InputContext.Nonce.v1')
        revision=get(hwnd,'PhotoshopMenu.InputContext.Revision.v1')
        canvas=get(hwnd,'PhotoshopMenu.InputContext.Canvas.Epoch.v1') or 0
        if (not nonce or not revision or serial!=ime.snapshot()[0] or
                nonce!=get(hwnd,'PhotoshopMenu.InputContext.Nonce.v1') or
                revision!=get(hwnd,'PhotoshopMenu.InputContext.Revision.v1') or
                canvas!=(get(hwnd,'PhotoshopMenu.InputContext.Canvas.Epoch.v1') or 0) or
                not ime.enabled() or ime.policy.pending):return None
        return (serial,hwnd,nonce,revision,canvas,report.get('ime_open'),report.get('tsf_disabled'),
                report.get('disable_requests'),report.get('restore_requests'))

    def layer_move_observation(self,sample,fresh,held):
        capture=sample.get('capture',0)
        for row in (sample,fresh):
            if (not row.get('workspace') or row.get('state')=='input' or row.get('other_blocked',True) or
                    row.get('capture',0)!=capture or bool(row.get('blocked'))!=bool(capture)):return None
        if held:
            if (not capture or not self.desktop.layer_move_choice_window(capture,sample['root']) or
                    not self.user.GetAsyncKeyState(1)&0x8000):return None
        elif capture:return None
        tick=self.tick()
        stamp=self.layer_move_ime_stamp(sample)
        return (capture,tick,stamp) if stamp is not None else None

    def layer_move_mouse_focus(self, native, generation, hwnd, pressed, released):
        # A masked result is valid only for the actual native choice whose
        # capture Photoshop independently reported during this press.
        try:stamp=self.layer_move_ime_stamp(native)
        except Exception:return None
        with self.lock:
            proof=self.mouse_focus
            if (not proof or generation!=(self.native_epoch,self.serial) or
                    proof[:4]!=(self.layer_move_scope(native),generation,hwnd,stamp) or
                    self.current['state']!='unknown'):
                return None
            prior,observed=proof[4:]
            now=self.tick()
            if (self.user.GetAsyncKeyState(1)&0x8000 or not 0<prior<pressed<=observed<=released<=now or
                    pressed==released or now-prior>200):return None
            self.mouse_focus=None
            self.layer_move_origin=None
            self.report['last_layer_move_focus']={'epoch':self.native_epoch,'capture':hwnd,'age_ms':now-observed,
                                                 'prior_age_ms':now-prior}
            return {'state':'non-input','root':native['root'],'focus':native['focus'],'epoch':self.native_epoch}

    def own_choice_transition(self,sample,fresh):
        # A late worker iteration can straddle release. Preserve only the
        # pre-press UIA origin when both native reads exclude other blockers.
        root=sample.get('root')
        captures={row.get('capture',0) for row in (sample,fresh)}
        if any(not row.get('workspace') or row.get('state')=='input' or row.get('other_blocked',True) or
               bool(row.get('blocked'))!=bool(row.get('capture')) for row in (sample,fresh)):
            return False
        owned=captures-{0}
        return len(owned)==1 and self.desktop.layer_move_choice_window(next(iter(owned)),root)

    def layer_move_native_focus(self,native,generation,choice):
        evidence=choice.get('native')
        names=('root','focus','layout','pid','thread','down','observed','up')
        if (not isinstance(evidence,dict) or set(evidence)!=set(names) or
                any(type(evidence[name]) is not int or evidence[name]<=0 for name in names)):
            return None
        hwnd,pressed,released=(choice.get(name) for name in ('hwnd','pressed','released'))
        if any(type(value) is not int or value<=0 for value in (hwnd,pressed,released)):
            return None
        scope=self.layer_move_scope(native)
        if (len(scope[0])!=4 or native.get('state')=='input' or not native.get('workspace') or
                native.get('blocked') or native.get('capture') or native.get('other_blocked',True) or
                tuple(evidence[name] for name in names[:5])!=(scope[0][0],scope[1],scope[2],scope[0][1],scope[0][3])):
            return None
        try:stamp=self.layer_move_ime_stamp(native)
        except Exception:return None
        if stamp is None:return None
        with self.lock:
            origin=self.layer_move_origin
            if (not origin or generation!=(self.native_epoch,self.serial) or origin[:3]!=(scope,generation,stamp) or
                    self.current['state']!='unknown' or released<=self.last_choice_release):
                return None
            prior=origin[3]
            now=self.tick()
            if (self.user.GetAsyncKeyState(1)&0x8000 or pressed>=released or
                    not 0<prior<evidence['down']<=pressed<=evidence['observed']<=evidence['up']<=released<=now or
                    now-prior>200):
                return None
            self.last_choice_release=released
            self.layer_move_origin=self.mouse_focus=None
            self.report['last_layer_move_focus']={'epoch':self.native_epoch,'capture':hwnd,'age_ms':now-evidence['observed'],
                                                 'prior_age_ms':now-prior,'source':'native-choice'}
            return {'state':'non-input','root':native['root'],'focus':native['focus'],'epoch':self.native_epoch},stamp

    def verify_mark_focus(self,root,focus,epoch,*,timeout=2.5):
        # Use the existing UIA worker. Its COM client belongs to that thread.
        import threading
        done=threading.Event()
        result={}
        with self.lock:
            if self.mark_probe or self.native_epoch!=epoch:return None
            probe=(root,focus,epoch,self.serial,done,result)
            self.mark_probe=probe
        self.wake.set()
        try:
            if done.wait(timeout):return result.get('identity')
        finally:
            with self.lock:
                if self.mark_probe is probe:self.mark_probe=None

    def complete_mark_probe(self):
        with self.lock:probe=self.mark_probe
        if not probe or probe[4].is_set():return
        root,focus,epoch,serial,done,result=probe
        stage='native-focus'
        start=time.monotonic()
        def current():
            with self.lock:
                return self.mark_probe is probe and self.native_epoch==epoch and self.serial==serial
        def matches(sample):
            return (sample.get('workspace') and not sample.get('blocked') and sample.get('state')!='input' and
                    sample.get('root')==root and sample.get('focus')==focus)
        try:
            before=self.native_sample()
            if not current() or not matches(before) or not self.accessibility or self.busy():return
            stage='new-tool-read'
            tool=self.desktop.read_new_input_tool(before['identity'])
            if not isinstance(tool,dict) or tool.get('isModal') is not False or not current():return
            stage='focused-control'
            row=self.accessibility.read()
            if control_state(row,before['pid'],True,tool)!='non-input':return
            stage='final-native-focus'
            after=self.native_sample()
            if (current() and matches(after) and before['identity']==after.get('identity') and
                    before['layout']==after.get('layout') and not self.user.GetAsyncKeyState(1)&0x8000):
                result['identity']={'root':root,'focus':focus,'epoch':epoch,'state':'non-input'}
        except Exception as error:
            self.report['mark_read_error_type']=type(error).__name__
        finally:
            self.report['last_mark_probe']={'root':root,'focus':focus,'epoch':epoch,'stage':stage,
                'confirmed':'identity' in result,'elapsed_ms':round((time.monotonic()-start)*1000)}
            done.set()

    def read_tool(self,identity):
        reader=getattr(self.desktop,'input_tool_state',None)
        value=reader() if reader else None
        if value and 0<=wall_time_ms(time.time)-value['created_at_ms']<=2500:return value
        return self.desktop.input_language_tool(identity=identity)

    def verify(self,request,reply):
        if (not isinstance(request,dict) or any(type(request.get(key)) is not int for key in ('verify_id','root','hwnd','input_epoch','expires_tick_ms')) or
            request['verify_id']<=0 or request['root']<=0 or request['hwnd']<=0 or request['input_epoch']<0 or type(request.get('need_ime')) is not bool):
            return
        with self.lock:
            self.refresh_serial+=1
            self.verification=(dict(request),reply,self.refresh_serial)
            self.layer_move_origin=None
            self.mouse_focus=None
            self.current={'state':'unknown','root':0,'focus':0,'epoch':self.native_epoch}
            self.report.update(self.current,transform_tab=False,caps_text_input=False)
        self.wake.set()

    def complete_verification(self,state,sample,serial,refresh=None):
        with self.lock:
            pending=self.verification
            if not pending:return
            request,reply,required_refresh=pending
            if state!='unknown' and (refresh is None or refresh<required_refresh):return
            self.verification=None
            valid=(serial==self.serial and request.get('input_epoch')==self.native_epoch and
                   request.get('root')==sample.get('root') and request.get('hwnd')==sample.get('focus'))
        now=self.tick()
        reason='scope-changed' if not valid else 'expired' if now>request['expires_tick_ms'] else 'state-unknown' if state=='unknown' else state
        self.report['last_guard_verification']={'id':request['verify_id'],'reason':reason,'elapsed_ms':max(0,now-request['expires_tick_ms']+200)}
        if not valid or state=='unknown' or now>request['expires_tick_ms']:reply(request,0);return
        reply(request,2 if state=='non-input' else 1)

    def native_sync(self):
        # The keyboard hook no longer waits for a verdict, so a changed verdict
        # must reach it immediately instead of at the 100 ms monitor tick.
        sync=getattr(self.desktop,'sync_native',None)
        if callable(sync):
            try:sync()
            except Exception:pass

    def invalidate(self,epoch=None):
        with self.lock:
            if type(epoch) is int:self.native_epoch=epoch
            self.serial+=1
            self.intent=None
            self.menu_origin=None
            self.layer_move_origin=None
            self.mouse_focus=None
            self.current={'state':'unknown','root':0,'focus':0,'epoch':self.native_epoch}
            self.report.update(self.current,transform_tab=False,caps_text_input=False)
        self.wake.set()
        self.native_sync()

    def protect(self,epoch=None):self.invalidate(epoch)
    def activity(self,epoch=None):self.invalidate(epoch)
    def edit_end(self,epoch=None):self.invalidate(epoch)
    def reconcile_epoch(self,epoch):
        if type(epoch) is int and epoch!=self.native_epoch:self.invalidate(epoch)

    def click(self,hwnd,root,epoch=None):
        super().click(hwnd,root)
        with self.lock:
            if type(epoch) is int:self.native_epoch=epoch
            self.menu_origin=None
            self.layer_move_origin=None
            self.mouse_focus=None
            self.current={'state':'unknown','root':0,'focus':0,'epoch':self.native_epoch}
            self.report.update(self.current,transform_tab=False,caps_text_input=False)
        self.native_sync()

    def refresh(self):
        with self.lock:self.refresh_serial+=1
        self.wake.set()

    def menu_open(self,mode):
        with self.lock:
            self.menu_origin=(dict(self.current),self.serial) if mode=='search' and self.current['state']=='non-input' else None

    def native_sample(self):return super().sample(include_accessibility=False)

    def menu_return(self,sample,serial):
        with self.lock:
            origin=self.menu_origin
            return bool(origin and origin[1]==serial==self.serial and sample.get('state')!='input' and not sample.get('blocked') and
                        origin[0]['root']==sample.get('root') and origin[0]['focus']==sample.get('focus') and
                        origin[0]['epoch']==self.native_epoch)

    def focus_changed(self,hwnd,epoch=None):
        self.reconcile_epoch(epoch)
        if not self.desktop._is_photoshop(hwnd) and not self.desktop._is_menu_window(hwnd):self.invalidate()
        else:
            try:
                serial=self.snapshot()[0];sample=self.native_sample()
                with self.lock:origin=self.menu_origin
                if self.menu_return(sample,serial):
                    with self.lock:
                        if self.serial==serial and self.menu_origin==origin:
                            self.serial+=1;serial=self.serial
                            self.menu_origin=(self.menu_origin[0],serial)
                        else:serial=None
                    if serial is not None:self.publish('non-input',sample,serial)
            except Exception:pass  # A failed native sample leaves the normal worker to recheck.
            self.refresh()

    def publish(self,state,sample,serial,move_focus=None,own_transition=False,*,transform_tab=False,caps_text_input=False):
        with self.lock:
            if serial!=self.serial:return
            self.mouse_focus=None
            if move_focus is None:
                if not own_transition or state!='unknown':self.layer_move_origin=None
            else:
                capture,tick,stamp=move_focus
                scope=self.layer_move_scope(sample),(self.native_epoch,serial),stamp
                if not capture and state=='non-input':self.layer_move_origin=(*scope,tick)
                elif state=='unknown':
                    prior=self.layer_move_origin
                    if prior and prior[:3]==scope and 0<tick-prior[3]<=200:
                        self.mouse_focus=(*scope[:2],capture,stamp,prior[3],tick)
                    else:self.layer_move_origin=None
            value={'state':state,'root':sample.get('root',0),'focus':sample.get('focus',0),'epoch':self.native_epoch}
            if transform_tab:value['transform_tab']=True
            if state=='input' and caps_text_input:value['caps_text_input']=True
            changed=self.current!=value
            self.current=value
            self.report.update(value,transform_tab=transform_tab,caps_text_input=value.get('caps_text_input',False))
        if changed:self.native_sync()

    def run(self):
        import pythoncom,win32gui
        from ctypes import wintypes as W
        pythoncom.CoInitializeEx(pythoncom.COINIT_MULTITHREADED)
        self.user=ctypes.WinDLL('user32',use_last_error=True)
        self.user.GetKeyboardLayout.argtypes=[W.DWORD];self.user.GetKeyboardLayout.restype=W.HANDLE
        self.user.GetPropW.argtypes=[W.HWND,W.LPCWSTR];self.user.GetPropW.restype=W.HANDLE
        self.tick=ctypes.WinDLL('kernel32',use_last_error=True).GetTickCount64
        self.tick.restype=ctypes.c_ulonglong
        context=None;tool=None;examined=None;refreshed=-1;tool_event=None;tool_observed_at=0
        try:
            try:self.accessibility=FocusAccessibility()
            except Exception as error:
                self.report['uia_error_type']=type(error).__name__
                import logging
                logging.exception('Shortcut input observer initialization failed')
            client_refresh=-1;next_uia_check=time.monotonic()+1;tool_backoff_until=0.0
            delay=.05
            while not self.desktop.stop.is_set():
                self.wake.wait(delay);self.wake.clear()
                if self.desktop.stop.is_set():break
                self.complete_mark_probe()
                delay=.05
                try:
                    if not getattr(self.desktop,'settings',{'enabled':True}).get('enabled',False):
                        self.publish('unknown',{},self.snapshot()[0]);context=None;tool=None;examined=None
                        continue
                    # The menu has its own input context; retain the PS guard for return.
                    if self.desktop._is_menu_window(win32gui.GetForegroundWindow()):
                        with self.lock:self.layer_move_origin=self.mouse_focus=None
                        continue
                    with self.lock:serial=self.serial;refresh=self.refresh_serial
                    if 'uia_error_type' in self.report and (refresh!=client_refresh or time.monotonic()>=next_uia_check):
                        client_refresh=refresh
                        next_uia_check=time.monotonic()+1
                        try:
                            self.accessibility=FocusAccessibility()
                            self.report.pop('uia_error_type',None)
                        except Exception as error:self.report['uia_error_type']=type(error).__name__
                    sample=self.sample()
                    self.report['observation']={**{k:sample[k] for k in ('state','root','focus','pid','class','layout','workspace','blocked','capture','other_blocked','foreign_focus') if k in sample},
                                                'accessibility':dict(sample.get('accessibility',{})),
                                                'observed_at_ms':round(time.time()*1000)}
                    self.report['uia_available']=self.accessibility is not None
                    if sample.get('foreign_focus') and self.desktop._is_menu_window(sample['foreign_focus']):
                        with self.lock:self.layer_move_origin=self.mouse_focus=None
                        continue
                    event_reader=getattr(self.desktop,'input_tool_event',None)
                    event=event_reader() if sample.get('root') and event_reader else None
                    if event and event!=tool_event:
                        tool_event=event
                        self.protect() if event[2]=='enter' else self.edit_end()
                        self.report['tool_events']=self.report.get('tool_events',0)+1
                        continue
                    key=(tuple(sample.get('identity',[])),sample.get('focus'),sample.get('layout'),serial)
                    if key!=context:context=key;tool=None;examined=None
                    row=sample.get('accessibility',{})
                    need_tool=(sample.get('workspace') and sample.get('state')=='unknown' and
                               control_state(row,sample.get('pid'))!='input' and
                               (row.get(30003) in CONTAINERS or self.accessibility is None and self.snapshot()[3] is not None))
                    reconcile=getattr(self.desktop,'input_focus_reconcile',None)
                    if tool and 'created_at_ms' in tool and time.time()*1000-tool['created_at_ms']>2500:examined=None
                    if (isinstance(tool,dict) and time.monotonic()-tool_observed_at>2.5 and
                            (tool.get('classID')=='distort' or tool.get('isModal') is True and type_tool(tool.get('classID')))):
                        examined=None  # On-demand tool replies may lack a timestamp.
                    if need_tool and key==examined and tool is None and not self.busy() and not sample.get('blocked') and reconcile and reconcile():examined=None
                    if need_tool and (key!=examined or refresh!=refreshed) and not self.busy() and not sample.get('blocked') and time.monotonic()>=tool_backoff_until:
                        examined=key;refreshed=refresh
                        self.report['tool_reads']+=1
                        try:
                            tool=self.read_tool(sample['identity'])
                            tool_observed_at=time.monotonic()
                            tool_backoff_until=0.0
                            self.report.pop('tool_error_type',None)
                        except (RuntimeError,OSError,ValueError) as error:
                            tool=None;self.report['tool_error_type']=type(error).__name__
                            if isinstance(error,FileNotFoundError):
                                tool_backoff_until=time.monotonic()+2.0
                        sample=self.sample()
                        if (tuple(sample.get('identity',[])),sample.get('focus'),sample.get('layout'),self.snapshot()[0])!=key:
                            with self.lock:self.layer_move_origin=self.mouse_focus=None
                            continue
                    if not need_tool:tool=None;examined=None
                    row=sample.get('accessibility',{})
                    tool_fresh=isinstance(tool,dict) and time.monotonic()-tool_observed_at<=2.5
                    if tool_fresh and 'created_at_ms' in tool:
                        tool_fresh=0<=wall_time_ms(time.time)-tool['created_at_ms']<=2500
                    # Do not publish state='input' with transform_tab=False from an expired
                    # distort sample while waiting to re-read tool state (e.g. UXP busy).
                    effective_tool=None if (isinstance(tool,dict) and tool.get('classID')=='distort' and not tool_fresh) else tool
                    state=self.focus_state(sample,effective_tool) if sample.get('root') else 'unknown'
                    held=bool(self.user.GetAsyncKeyState(1)&0x8000)
                    fresh=self.native_sample()
                    if self.layer_move_scope(fresh)!=key[:3]:
                        with self.lock:self.layer_move_origin=self.mouse_focus=None
                        continue
                    move_focus=None;own_transition=False
                    if state=='non-input' and getattr(self.desktop,'layer_move_active',False):
                        tool_current=tool_fresh and tool.get('isModal') is False
                        if ((row.get(30003) not in CONTAINERS or tool_current) and
                                control_state(row,sample.get('pid'),True,tool)=='non-input'):
                            try:
                                move_focus=self.layer_move_observation(sample,fresh,held)
                                if move_focus is None:own_transition=self.own_choice_transition(sample,fresh)
                            except Exception:pass  # This optional proof must never change the general guard.
                    if sample.get('blocked') or held or own_transition:state='unknown'
                    if state=='input':
                        with self.lock:self.menu_origin=None
                    elif state=='unknown' and self.menu_return(fresh,serial):state='non-input'
                    with self.lock:
                        if self.verification and refresh<self.verification[2]:continue
                    # PS 25 reports Free Transform as a modal "distort" tool.
                    # Preserve the modal guard for other keys and IME policy.
                    transform_tab=(state=='input' and tool_fresh and
                        tool.get('classID')=='distort' and tool.get('isModal') is True and
                        sample.get('workspace') and sample.get('class')=='PSViewC' and
                        sample.get('state')=='unknown' and not fresh.get('blocked') and
                        fresh.get('state')=='unknown' and row.get(30003)==50033 and
                        row.get(30020)==sample.get('focus') and row.get(30040) is False and
                        row.get(30033) is False and row.get(30043) is False)
                    # A generic modal tool is enough to block shortcuts, but
                    # only a real editor should receive native Caps Lock.
                    caps_text_input=(state=='input' and sample.get('workspace') and not fresh.get('blocked') and
                        (sample.get('state')=='input' or control_state(row,sample.get('pid'))=='input' or
                         tool_fresh and tool.get('isModal') is True and type_tool(tool.get('classID'))))
                    self.publish(state,sample,serial,move_focus,own_transition,transform_tab=transform_tab,
                                 caps_text_input=caps_text_input)
                    self.complete_verification(state,sample,serial,refresh)
                    if sample.get('state')=='outside' and fresh.get('state')=='outside':
                        delay=2  # The native foreground event wakes the worker immediately on return.
                    self.report.update(tool=tool.get('classID') if isinstance(tool,dict) else None,
                                       tool_modal=tool.get('isModal') if isinstance(tool,dict) else None)
                    self.report.pop('error_type',None)
                except Exception as error:
                    try:fresh=self.native_sample()
                    except Exception:fresh={}
                    self.publish('non-input' if self.menu_return(fresh,self.snapshot()[0]) else 'unknown',fresh,self.snapshot()[0])
                    self.report['error_type']=type(error).__name__
                    self.complete_verification('unknown',fresh,self.snapshot()[0])
                    examined=None
        finally:
            self.invalidate();self.accessibility=None;pythoncom.CoUninitialize()
