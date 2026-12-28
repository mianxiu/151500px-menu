"""One authenticated, read-only tool observation; unknown requests are not republished."""
import json
import math
import secrets
import time
import threading
import hashlib
from contextlib import nullcontext
from datetime import datetime
from .settings import atomic_json
from .plugin_data_watcher import PluginDataWatcher
from .uxp_bridge import UxpTransport,publish_request

def previous_tool_producer_exited(session,identity):
    """Legacy records lack a PID: require a newer, sole, pinned PS process."""
    try:
        if not isinstance(identity,(list,tuple)) or len(identity)!=4 or type(identity[1]) is not int:return False
        stamp,suffix=session.split('-',1)
        if not 13<=len(stamp)<=16 or not stamp.isdigit() or not suffix or any(c not in '0123456789abcdef' for c in suffix):return False
        created=datetime.fromisoformat(identity[2])
        if created.tzinfo is None or int(stamp)>=created.timestamp()*1000:return False
        from .uxp_management import photoshop_process_ids
        if photoshop_process_ids()!=(identity[1],):return False
        import win32api,win32process,win32event,win32con
        handle=win32api.OpenProcess(0x1000|0x100000,False,identity[1])
        try:
            return (str(win32process.GetProcessTimes(handle)['CreationTime'])==identity[2] and
                    win32event.WaitForSingleObject(handle,0)==win32con.WAIT_TIMEOUT)
        finally:handle.Close()
    except Exception:return False

class ToolReadError(RuntimeError):
    def __init__(self,reason,message,details=None):
        super().__init__(message)
        self.reason=reason;self.details=details or {}

def host_failure(value):
    """Only known tool fields may leave the private mailbox, never raw errors."""
    error=value.get('error')
    if not isinstance(error,str):return {'reason':'host-tool-failed'}
    if 'expired-before-read' in error:return {'reason':'expired-before-read'}
    if 'Unsupported tool state: ' in error:
        details={'reason':'unsupported-tool-state'}
        try:
            row=json.loads(error.split('Unsupported tool state: ',1)[1])
            tool=row.get('classID')
            if isinstance(tool,str) and tool.isascii() and tool.isidentifier() and tool.endswith('Tool') and len(tool)<=80:details['classID']=tool
            if row.get('isModal') in ('true','false','undefined','null'):details['isModal']=row['isModal']
        except (ValueError,TypeError,AttributeError):pass
        return details
    return {'reason':'host-tool-failed'}


class ToolObservation:
    def __init__(self,transport):
        self.lock=threading.RLock()
        self.transport=transport
        self.path=transport.config.parent/'input-tool-pending.json'
        self.retry_after=None
        self.report={'state':'idle'}
        self.last_failure=None
        self.identity=None
        self.last_retired_unknown=None
        self.retirement=None
        self.retirement_scope=None;self.retirement_retry_after=0
        self.recheck_generation=0
        self.blocked_live_session=None
        self.retire_after=None

    def snapshot(self):
        return {**self.report,'last_failure':dict(self.last_failure) if self.last_failure else None,
                'retirement':dict(self.retirement) if self.retirement else None,
                'last_retired_unknown':dict(self.last_retired_unknown) if self.last_retired_unknown else None}

    def settled_read(self,request,folder,heartbeat):
        """A receipt writer publishes this watermark only after its last durable write."""
        if heartbeat['session']!=request['session'] or time.time()*1000-request['expires_at_ms']<=5000:return False
        try:
            path=folder/'input-tool-state.json'
            if path.stat().st_size>2048:return False
            value=json.loads(path.read_bytes())
            proof=value.get('settled_read')
            token=self.transport.token() if isinstance(self.transport,UxpTransport) else json.loads(self.transport.config.read_text('utf-8-sig'))['token']
            return (type(value.get('schema')) is int and value['schema']==1 and value.get('session')==request['session'] and
                    value.get('token')==token and isinstance(proof,dict) and proof.get('id')==request['id'] and
                    type(proof.get('completed_at_ms')) in (int,float) and math.isfinite(proof['completed_at_ms']) and
                    0<proof['completed_at_ms']<=value['created_at_ms']<=time.time()*1000+250)
        except (OSError,ValueError,TypeError,KeyError,AttributeError):return False

    def retire_previous(self,request,folder,heartbeat,identity):
        scope=(request['id'],heartbeat['session'],tuple(identity) if identity else None)
        now=time.monotonic()
        if scope==self.retirement_scope and now<self.retirement_retry_after:return False
        self.retirement_scope=scope;self.retirement_retry_after=now+1
        self.retirement={'state':'blocked','reason':'producer-exit-unconfirmed'}
        same_session=request['session']==heartbeat['session']
        def stopped():
            if same_session:return self.settled_read(request,folder,heartbeat)
            return previous_tool_producer_exited(request['session'],identity)
        if not identity or not stopped():return False
        self.retirement={'state':'blocked','reason':'request-newer-than-current-process'}
        if not same_session and request['expires_at_ms']>=datetime.fromisoformat(identity[2]).timestamp()*1000:return False
        folders=[folder]
        storage=getattr(self.transport,'storage',None)
        if storage is not None and not same_session:
            folders+=list(storage.glob('*/External/com.15100px.menu.offline-probe/PluginData'))
        matches=[];conflicting=False
        for candidate in dict.fromkeys(path.resolve() for path in folders):
            try:
                path=candidate/'input-tool-request.json'
                if path.stat().st_size>2048:conflicting=True;continue
                wire=json.loads(path.read_text('utf-8'))
                if (isinstance(wire,dict) and set(wire)=={'schema','id','session','expires_at_ms','token'} and
                    type(wire['schema']) is int and wire['schema']==1 and
                    all(wire.get(k)==request[k] for k in ('id','session','expires_at_ms')) and
                    isinstance(wire['token'],str) and wire['token']):
                    matches.append(candidate)
                elif not isinstance(wire,dict) or wire.get('id')==request['id'] or set(wire)!={'schema','id','session','expires_at_ms','token'}:
                    conflicting=True
            except FileNotFoundError:continue
        # A missing/overwritten wire envelope need not block a strictly
        # identified, published observation from a verified dead producer.
        # Multiple PluginData stores cannot be attributed safely without it.
        candidates=list(dict.fromkeys(path.resolve() for path in folders if path.is_dir()))
        reconstructed=not matches and not conflicting and len(candidates)==1
        if len(matches)!=1 and not reconstructed:
            self.retirement={'state':'blocked','reason':'original-readonly-envelope-unavailable' if not matches else 'original-readonly-envelope-ambiguous'}
            return False
        original=candidates[0] if reconstructed else matches[0]
        self.retirement={'state':'verifying','reason':'archive-before-release'}
        paths=[('runtime',self.path),('runtime',self.path.with_suffix('.json.tmp')),('runtime',self.transport.config),
               ('runtime',self.path.with_name('input-tool-last-failure.json'))]
        paths += [('mailbox',original/name) for name in ('input-tool-request.json','input-tool-response.json','input-tool-event.json','input-tool-state.json','probe-last.json')]
        temporary=list(original.glob('input-tool-*.tmp'))
        if len(temporary)>64:raise ToolReadError('retirement-blocked','旧工具观察临时证据超限，保留原保护')
        paths += [('mailbox',path) for path in temporary]
        files=[];raw={};total=0
        for side,path in paths:
            try:
                if path.stat().st_size>1024*1024:raise ToolReadError('retirement-blocked','旧工具观察证据超限，保留原保护')
                data=path.read_bytes()
            except FileNotFoundError:continue
            total+=len(data)
            if total>4*1024*1024:raise ToolReadError('retirement-blocked','旧工具观察证据超限，保留原保护')
            raw[path]=data
            files.append({'side':side,'name':path.name,'sha256':hashlib.sha256(data).hexdigest(),'bytes_hex':data.hex()})
        if self.path not in raw or json.loads(raw[self.path])!=request:raise ToolReadError('pending-changed','旧工具观察身份变化，保留原保护')
        files.sort(key=lambda row:(row['side'],row['name']))
        evidence={'schema':1,'state':'unknown','request':request,'files':files,'original_producer_exited':not same_session,'original_read_settled':same_session,
                  'original_envelope_matched':not reconstructed,'mailbox_path':str(original.resolve()),'runtime_path':str(self.path.parent.resolve()),
                  'current_identity':list(identity),'current_session':heartbeat['session'],
                  'original_republished':False,'marked_successful':False,'retired_at_ms':round(time.time()*1000)}
        name=request['id']+'-'+hashlib.sha256(raw[self.path]).hexdigest()+'.json'
        legacy=self.path.parent/'input-tool-unknown-history'/name
        archive=legacy if legacy.exists() else self.path.parent/'ime-readonly-archive'/name
        if not archive.exists():atomic_json(archive,evidence)
        if archive.stat().st_size>10*1024*1024:raise ToolReadError('retirement-blocked','旧工具观察归档超限，保留原保护')
        saved=json.loads(archive.read_text('utf-8'))
        diagnostic_names=('probe-last.json','input-tool-event.json','input-tool-state.json')
        if (saved.get('state')!='unknown' or saved.get('request')!=request or not isinstance(saved.get('files'),list) or
            saved.get('mailbox_path')!=str(original.resolve()) or saved.get('runtime_path')!=str(self.path.parent.resolve()) or
            saved.get('original_producer_exited')!=(not same_session) or (same_session and saved.get('original_read_settled') is not True) or saved.get('original_republished') is not False or saved.get('marked_successful') is not False):
            raise ToolReadError('retirement-blocked','旧工具观察归档未核验，保留原保护')
        try:
            for row in saved['files']:
                if (not isinstance(row,dict) or set(row)!={'side','name','sha256','bytes_hex'} or
                    row['side'] not in ('runtime','mailbox') or not isinstance(row['name'],str) or
                    not isinstance(row['bytes_hex'],str) or hashlib.sha256(bytes.fromhex(row['bytes_hex'])).hexdigest()!=row['sha256']):
                    raise ValueError('archive')
        except (ValueError,TypeError,KeyError):raise ToolReadError('retirement-blocked','旧工具观察归档原始文件校验失败，保留原保护') from None
        if ([row for row in saved['files'] if row['name'] not in diagnostic_names]!=
            [row for row in files if row['name'] not in diagnostic_names]):
            raise ToolReadError('retirement-blocked','旧工具观察归档与原始文件不同，保留原保护')
        if (not stopped() or self.transport.observe()[1]['session']!=heartbeat['session'] or
            any(path.read_bytes()!=data for path,data in raw.items() if path.name not in diagnostic_names)):
            raise ToolReadError('retirement-blocked','旧工具观察或宿主发生变化，保留原保护')
        self.path.unlink()
        self.recheck_generation+=1
        self.retirement={'state':'retired-unknown','reason':'receipt-writer-finished' if same_session else 'original-producer-exited'}
        self.last_retired_unknown={'state':'unknown','request_id':request['id'],'original_producer_exited':not same_session,'original_read_settled':same_session,
                                   'original_republished':False,'retired_at_ms':round(time.time()*1000)}
        return True

    def event_detail(self):
        try:
            folder,heartbeat=self.transport.observe()
            path=folder/'input-tool-event.json'
            if path.stat().st_size>2048:return None
            value=json.loads(path.read_text('utf-8'))
            token=self.transport.token() if isinstance(self.transport,UxpTransport) else json.loads(self.transport.config.read_text('utf-8-sig'))['token']
            stamp=value.get('created_at_ms')
            if (type(value.get('schema')) is int and value['schema']==1 and value.get('session')==heartbeat['session'] and value.get('token')==token and
                type(value.get('sequence')) is int and value['sequence']>0 and value.get('state') in ('enter','exit') and
                value.get('tool') in ('txBx','typeCreateOrEditTool','typeVerticalCreateOrEditTool','typeCreateMaskTool','typeVerticalCreateMaskTool','typeMaskTool','typeVerticalMaskTool') and value.get('kind')=='tool' and
                type(stamp) in (int,float) and math.isfinite(stamp) and 0<=time.time()*1000-stamp<=2000):
                return {'session':value['session'],'sequence':value['sequence'],'state':value['state'],
                        'created_at_ms':stamp}
        except (RuntimeError,OSError,ValueError,TypeError,AttributeError):pass

    def event(self):
        value=self.event_detail()
        if value:return value['session'],value['sequence'],value['state']

    def state(self,*,session=None,max_age_ms=24*60*60*1000):
        """Latest authenticated tool/modal snapshot; local file cache only."""
        try:
            folder,heartbeat=self.transport.observe()
            if session is not None and heartbeat['session']!=session:return None
            path=folder/'input-tool-state.json'
            info=path.stat()
            if info.st_size>2048:return None
            key=(str(path),info.st_mtime_ns,info.st_size)
            if getattr(self,'_state_key',None)!=key:
                self._state_key=None
                self._state_value=json.loads(path.read_text('utf-8'))
                self._state_key=key
            value=self._state_value
            token=self.transport.token() if isinstance(self.transport,UxpTransport) else json.loads(self.transport.config.read_text('utf-8-sig'))['token']
            stamp=value.get('created_at_ms')
            tool=value.get('tool')
            valid=(type(value.get('schema')) is int and value['schema']==1 and value.get('session')==heartbeat['session'] and
                   value.get('token')==token and type(value.get('sequence')) is int and value['sequence']>0 and
                   isinstance(tool,str) and tool.isascii() and tool.isidentifier() and 1<=len(tool)<=80 and
                   type(value.get('isModal')) is bool and type(stamp) in (int,float) and math.isfinite(stamp) and
                   -2000<=time.time()*1000-stamp<=max_age_ms)
            return ({'classID':tool,'isModal':value['isModal'],'sequence':value['sequence'],
                     'created_at_ms':stamp} if valid else None)
        except (RuntimeError,OSError,ValueError,TypeError,AttributeError):
            return None

    def reconcile(self):
        with self.lock:
            if self.path.exists():
                try:self.read(publish=False,wait=False,identity=self.identity)
                except RuntimeError:pass
                return not self.path.exists()
            if self.retry_after is not None and time.monotonic()>=self.retry_after:
                self.retry_after=None;self.recheck_generation+=1;return True
            return False

    def finish_for_restart(self):
        """After the observers stop, retire only a provably settled read. Never publish."""
        return self._retire_settled()

    def retire_if_due(self):
        """The live tool feed can make both focus workers stop looking for a late receipt."""
        due=self.retire_after
        if due is None or time.monotonic() < due:
            return False
        return self._retire_settled(periodic=True)

    def _retire_settled(self, *, periodic=False):
        if not self.lock.acquire(blocking=False):
            return False
        try:
            if periodic and (self.retire_after is None or time.monotonic() < self.retire_after):
                return False
            if not self.path.exists():
                self.retire_after=None
                return True
            if periodic:
                self.retire_after=time.monotonic()+5
                if not self.identity:
                    return False
            try:
                self.read(publish=False, wait=False, identity=self.identity, new_request=True)
            except (RuntimeError, OSError, ValueError, TypeError):
                return False
            return not self.path.exists()
        finally:
            self.lock.release()

    def reconciler(self):
        """Each worker observes recovery of the shared mailbox independently."""
        seen=self.recheck_generation
        seen_live=None
        def recheck():
            nonlocal seen,seen_live
            if not self.lock.acquire(blocking=False):return False
            try:
                self.reconcile()
                if self.path.exists():
                    if self.blocked_live_session is None:return False
                    current=self.state(session=self.blocked_live_session,max_age_ms=2000)
                    if current is None:return False
                    live=(self.blocked_live_session,current['sequence'])
                    if live==seen_live:return False
                    seen_live=live
                    return True
                if self.retry_after is not None or seen==self.recheck_generation:return False
                seen=self.recheck_generation
                return True
            finally:self.lock.release()
        return recheck

    def read_new(self,identity):
        # A mark probe must use its own request, even if an earlier receipt has arrived.
        return self.read(identity=identity,new_request=True)

    def read(self,publish=True,wait=True,identity=None,*,new_request=False):
        with self.lock:
            try:
                value=self._read(publish,wait,identity,new_request=new_request)
                self.retire_after=None
                self.report={'state':'ready' if value else 'idle','observed_at_ms':round(time.time()*1000)}
                return value
            except (RuntimeError,OSError,ValueError,TypeError) as error:
                if self.retire_after is None and self.identity and getattr(error,'reason',None) in (
                        'request-unconfirmed','previous-read-unconfirmed','pending-session-changed'):
                    self.retire_after=time.monotonic()+6
                self.report={'state':'failed','reason':getattr(error,'reason','transport-unavailable'),
                             'error_type':type(error).__name__,'observed_at_ms':round(time.time()*1000)}
                if isinstance(error,ToolReadError) and error.details:self.last_failure={**error.details,'observed_at_ms':self.report['observed_at_ms']}
                raise

    def _read(self,publish=True,wait=True,identity=None,*,new_request=False):
        try:
            folder,heartbeat=self.transport.observe()
            if identity is not None:
                # A previous PS process can leave a fresh-looking heartbeat on disk.
                if not isinstance(identity,(list,tuple)) or len(identity)!=4:raise ToolReadError('invalid-host-identity','ENG宿主身份无效；未发布读取')
                created=datetime.fromisoformat(identity[2])
                if created.tzinfo is None:raise ToolReadError('invalid-host-identity','ENG宿主时间身份无效；未发布读取')
                if int(heartbeat['session'].split('-')[0])<created.timestamp()*1000:
                    raise ToolReadError('previous-host-heartbeat','ENG执行插件尚未属于当前PS进程；等待就绪，未发布读取')
                self.identity=list(identity)
        except (RuntimeError,OSError,ValueError):
            # No request exists yet: cold-start readiness must not wait for a key.
            if publish and not self.path.exists():self.retry_after=time.monotonic()+1
            raise
        if tuple(int(v) for v in heartbeat['probe_version'].split('.'))<(0,3,66):
            if publish and not self.path.exists():self.retry_after=time.monotonic()+1
            raise ToolReadError('executor-too-old','ENG工具编辑状态需要UXP0.3.66；未尝试切换')
        token=self.transport.token() if isinstance(self.transport,UxpTransport) else json.loads(self.transport.config.read_text('utf-8-sig'))['token']
        request=None
        if self.path.exists():
            if self.path.stat().st_size>2048:raise ToolReadError('pending-invalid','ENG原观察身份损坏，未重发')
            request=json.loads(self.path.read_text('utf-8'))
            if (not isinstance(request,dict) or type(request.get('schema')) is not int or request['schema'] not in (1,2) or
                set(request)!=({'schema','id','session','expires_at_ms','publication'} if request['schema']==2 else {'schema','id','session','expires_at_ms'}) or
                request['schema']==2 and request['publication'] not in ('prepared','published') or
                not isinstance(request['id'],str) or len(request['id'])!=32 or
                any(c not in '0123456789abcdef' for c in request['id']) or
                not isinstance(request['session'],str) or not request['session'] or
                type(request['expires_at_ms']) not in (int,float) or not math.isfinite(request['expires_at_ms'])):
                raise ToolReadError('pending-invalid','ENG原观察身份损坏，未重发')
            if new_request or request['session']!=heartbeat['session']:
                if not self.retire_previous(request,folder,heartbeat,identity):
                    if new_request:
                        raise ToolReadError('previous-read-unconfirmed','上次输入状态读取仍待确认')
                    # A recent authenticated publication from the verified live
                    # session is independent of the older request and its slot.
                    if publish and identity is not None:
                        self.blocked_live_session=heartbeat['session']
                        current=self.state(session=self.blocked_live_session,max_age_ms=2000)
                        if current is not None:return current
                    raise ToolReadError('pending-session-changed','ENG观察会话变化；旧生产者或原只读请求未确认，保留原身份，不重发')
                request=None
        self.blocked_live_session=None
        if request is None:
            if not publish:return None
            request={'schema':2,'id':secrets.token_hex(16),'session':heartbeat['session'],
                     'expires_at_ms':time.time()*1000+1000,'publication':'prepared'}
            atomic_json(self.path,request)
            wire={key:value for key,value in request.items() if key!='publication'};wire.update(schema=1,token=token)
            temporary=folder/('input-tool-request-'+request['id']+'.tmp')
            try:
                temporary.write_text(json.dumps(wire,ensure_ascii=False),'utf-8')
                publish_request(temporary,folder/'input-tool-request.json')
            except OSError as error:
                # This publisher cannot raise after an accepted atomic rename.
                atomic_json(self.path.with_name('input-tool-unpublished-'+request['id']+'.json'),
                    {'request':request,'publication_failed':True,'host_request_published':False,'error_type':type(error).__name__,'winerror':getattr(error,'winerror',None)})
                if json.loads(self.path.read_text('utf-8'))!=request:raise ToolReadError('pending-changed','ENG观察身份已变化，保留原记录') from error
                self.path.unlink();self.retry_after=time.monotonic()+1
                raise ToolReadError('publication-failed','ENG读取未发布；文件暂被占用，稍后重新观察当前状态') from error
            request={**request,'publication':'published'}
            atomic_json(self.path,request)
        if request['session']!=heartbeat['session']:raise ToolReadError('pending-session-changed','ENG观察会话变化；保留原身份，不重发')
        with PluginDataWatcher(folder) if wait else nullcontext() as changes:
            deadline=time.monotonic()+.5
            first=True
            while first or wait and time.monotonic()<deadline:
                first=False
                try:
                    path=folder/'input-tool-response.json'
                    if path.stat().st_size>4096:raise ToolReadError('response-too-large','ENG工具观察记录超限，未切换')
                    value=json.loads(path.read_text('utf-8'))
                    if isinstance(value,dict) and all(value.get(k)==v for k,v in {'schema':1,'id':request['id'],'session':request['session'],'token':token}.items()):
                        if value.get('phase') not in ('completed','failed'):raise ToolReadError('response-invalid','ENG观察终态无效')
                        stamp=value.get('completed_at_ms')
                        if type(stamp) not in (int,float) or not math.isfinite(stamp) or stamp>time.time()*1000+250:
                            raise ToolReadError('response-time-invalid','ENG观察终态时间无效，保留原身份')
                        if self.transport.observe()[1]['session']!=request['session']:raise ToolReadError('pending-session-changed','ENG观察会话变化')
                        if value['phase']=='completed' and (not isinstance(value.get('classID'),str) or
                            not value['classID'].isascii() or not value['classID'].isidentifier() or
                            not 1<=len(value['classID'])<=80 or type(value.get('isModal')) is not bool):
                            raise ToolReadError('response-fields-invalid','ENG观察终态字段无效，保留原身份')
                        failure=host_failure(value) if value['phase']=='failed' else {'reason':'tool-state-stale'} if time.time()*1000-stamp>500 else None
                        if failure:
                            atomic_json(self.path.with_name('input-tool-last-failure.json'),{'request':request,'failure':failure,'completed_at_ms':stamp})
                        self.path.unlink()
                        self.recheck_generation+=1
                        if failure:
                            self.retry_after=time.monotonic()+.2
                            raise ToolReadError(failure['reason'],'ENG工具状态失败／失鲜，未切换',failure)
                        self.retry_after=None
                        return {'classID':value['classID'],'isModal':value['isModal']}
                except (FileNotFoundError,PermissionError,json.JSONDecodeError):pass
                if changes is not None:changes.wait(min(.025,max(0,deadline-time.monotonic())))
        if not new_request and identity and self.settled_read(request,folder,heartbeat) and self.retire_previous(request,folder,heartbeat,identity):
            self.retry_after=time.monotonic()
            return None
        raise ToolReadError('request-unconfirmed','ENG原工具观察尚未确认，保留身份；不重发或COM回退')
