"""Durable identity of one submitted UXP mutation; recovery only reads receipts."""
from datetime import datetime
import json
import os
from pathlib import Path
import re
import time
import threading
from .commands import DOCUMENT_CREATIONS, PAINT_CLIPBOARD, SHAPE_TOOLS, validate_command
from .operation_target import validate_target
from .tasks import STATES
from .wall_clock import wall_time_ms
from . import gradient_map, gradient_map_diagnostic


CLIPBOARD_ACTIONS = {
    'copyShapeFill': frozenset(('shape.copyFill',)),
    'copyFillStyle': frozenset(('shape.copyFillStyle',)),
    'copyStyle': frozenset(('copyStyle', 'shape.copyPaint', *(key for key in PAINT_CLIPBOARD if key.startswith('shape.copy')))),
    'pasteStyle': frozenset(('pasteStyle', 'shape.pastePaint', *(key for key in PAINT_CLIPBOARD if key.startswith('shape.paste')))),
}

TASK_RECORD_FIELDS = ('id','action','label','channel','created_at','target','elapsed_ms','timeline')
TASK_PHASE_FIELDS = ('state','started_at','start_elapsed_ms','duration_ms')


def arrangement_group_matches(proof, target, managed):
    """Only an explicitly planned in-place edit may return the selected group."""
    group = proof.get('group_id')
    if (type(group) is not int or group <= 0 or
            proof.get('group_sources', False) is not (managed is not None)):
        return False
    if managed == 'update':
        return target['layer_ids'] == [group] and target['active_layer_id'] == group
    return group not in target['layer_ids']


def arrangement_mode(payload):
    if payload.get('params', {}).get('group_sources') is True:
        return 'update' if payload.get('replace_group') is True else 'create'
    return None


def _dated(value):
    if not isinstance(value,str) or len(value)>64 or datetime.fromisoformat(value).tzinfo is None:
        raise ValueError('Invalid task recovery timestamp')


def _milliseconds(value):
    return type(value) is int and 0<=value<=2**53-1


def _allows_empty_selection(operation, action):
    return operation=='set_label' and (action in SHAPE_TOOLS or action in DOCUMENT_CREATIONS or action=='dimension.apply')


def _journal_target(value, session, *, capture=False, documents=False, allow_empty=False, collapse=False):
    if not isinstance(value,dict) or value.get('session')!=session or value.get('instance_binding',session)!=session:
        raise ValueError('Invalid task recovery session')
    if capture:
        if value.get('capture_current') is not True:
            raise ValueError('Missing deferred target binding')
        target={'capture_current':True}
    elif documents:
        ids,active=value.get('document_ids'),value.get('active_document_id')
        if (not isinstance(ids,list) or len(ids)>4096 or any(type(i) is not int or i<=0 for i in ids) or
                len(set(ids))!=len(ids) or (type(active) is not int or active not in ids if ids else active is not None)):
            raise ValueError('Invalid task recovery document set')
        target={'document_ids':sorted(ids),'active_document_id':active}
    elif (allow_empty and type(value.get('document_id')) is int and value['document_id']>0
          and value.get('layer_ids')==[] and 'active_layer_id' in value and value['active_layer_id'] is None):
        target={'document_id':value['document_id'],'active_layer_id':None,'layer_ids':[]}
    else:
        target=validate_target(value)
        if len(target['layer_ids'])>4096:raise ValueError('Task recovery selection exceeds the limit')
        if collapse:
            # The menu freezes the parent IDs too. Dropping these would make
            # even a successful task disagree with its own durable record.
            groups=value.get('collapse_group_ids')
            if (not isinstance(groups,list) or not 0<len(groups)<=len(target['layer_ids']) or
                    any(type(i) is not int or i<=0 for i in groups) or groups!=sorted(set(groups))):
                raise ValueError('Invalid group collapse target')
            target['collapse_group_ids']=list(groups)
    return {**target,'session':session}


def _document_scope(operation, action, target):
    return operation=='new_document' or action=='stability.internal' and 'document_ids' in target


def _request_action(request):
    if request['operation']=='new_document':return ('document.recent',)
    command=request.get('command')
    if command=='label':
        color=request.get('color')
        return ('color','label.orange') if color=='orange' else ('label.'+str(color),)
    if command in ('shape.preview','shape.legacy.preview'):return ('shape.paint',)
    if command=='text.object' and request.get('object_proof') is True:return ('text.proof',)
    if command=='clipboard.smartPaste':return ('pasteStyle',)
    return (command,)



def captured_target(response, session):
    value=response.get('captured_target')
    if not isinstance(value,dict) or value.get('session')!=session:
        raise ValueError('Missing captured target/session')
    return {**validate_target(value),'session':session,'instance_binding':session}


def checked_clipboard_reply(name, details, target=None):
    allowed = CLIPBOARD_ACTIONS[name]
    if not isinstance(details, dict) or type(details.get('executed', False)) is not bool:
        raise ValueError('剪贴板执行回执格式无效')
    if details.get('executed'):
        command, count = details.get('command'), details.get('count')
        cancelled = details.get('cancelled', False)
        if (not isinstance(command, str) or command not in allowed or details.get('verified') is not True or
                type(count) is not int or type(cancelled) is not bool or not target or
                count != (0 if cancelled else len(target['layer_ids']))):
            raise ValueError('剪贴板执行回执未核验')
        return
    commands = details.get('commands')
    if (not isinstance(commands, list) or
            any(not isinstance(command, str) or command not in allowed for command in commands) or
            len(commands) != len(set(commands)) or len(commands) == 1 or commands and not target):
        raise ValueError('剪贴板选项回执格式无效')
    if name == 'pasteStyle' and (details.get('verified') is not True or details.get('not_executed') is not True):
        raise ValueError('粘贴选项缺少未执行回执')

class PendingUxp:
    def __init__(self, path, storage):
        self.path = Path(path)
        self.storage = Path(storage).resolve()
        self.value = None
        self.error = ''
        self._execution_lock=threading.Lock()
        if self.path.exists():
            try:
                if self.path.stat().st_size>131072:raise ValueError('Pending record exceeds the limit')
                value = json.loads(self.path.read_text('utf-8'))
                self.validate(value)
                self.value = value
            except Exception:
                self.error = 'UXP 待核对记录损坏，已阻止修改；请保留记录并检查 Photoshop'

    def validate(self, value):
        if value.get('schema') != 1 or not re.fullmatch('[0-9a-f]{32}', value.get('id', '')):
            raise ValueError('Invalid pending request')
        if not re.fullmatch('[0-9a-f]{32}', value.get('task_id', '')) or not isinstance(value.get('session'), str) or not value['session']:
            raise ValueError('Invalid task/session')
        folder = Path(value['folder']).resolve()
        folder.relative_to(self.storage)
        if folder.name != 'PluginData' or folder.parent.name != 'com.15100px.menu.offline-probe':
            raise ValueError('Invalid plugin data folder')
        if value.get('operation') not in ('set_label', 'new_document'):
            raise ValueError('Not a modifying request')
        if 'preview_command' in value and value['preview_command'] not in ('shape.preview','shape.legacy.preview','layer.frame','text.proof'):
            raise ValueError('Invalid preview execution identity')
        if 'thumbnail' in value and (value['thumbnail'] is not True or value.get('operation')!='set_label'):
            raise ValueError('Invalid thumbnail receipt identity')
        if 'capture_current' in value and value['capture_current'] is not True:
            raise ValueError('Invalid target binding mode')
        if 'smart_paste' in value and (value['smart_paste'] is not True or value['operation']!='set_label' or
                value.get('capture_current') is not True):
            raise ValueError('Invalid clipboard receipt identity')
        if 'task_record' in value:self._validate_task_record(value)
        if 'arrangement' in value:
            expected=value['arrangement']
            if (value['operation']!='set_label' or not isinstance(expected,dict)
                    or set(expected)-{'managed'}!={'target','revision','count'}
                    or 'managed' in expected and expected['managed'] not in ('create','update')
                    or not isinstance(expected['revision'],str) or not 1<=len(expected['revision'])<=192
                    or type(expected['count']) is not int or not 1<=expected['count']<=128
                    or len(validate_target(expected['target'])['layer_ids'])>16
                    or expected.get('managed')=='update' and len(expected['target']['layer_ids'])!=1
                    or expected['target'].get('session')!=value['session']):
                raise ValueError('Invalid arrangement journal')
            task=value.get('task_record')
            if task and any(task['target'].get(k)!=v for k,v in expected['target'].items()):
                raise ValueError('Arrangement target does not match task')
        if 'require_effect_exit' in value and (value['require_effect_exit'] is not True or 'effect_gradient_target' not in value):
            raise ValueError('Invalid gradient overlay exit requirement')
        if 'effect_gradient_target' in value:
            target=value['effect_gradient_target']
            if (value['operation']!='set_label' or len(validate_target(target)['layer_ids'])!=1 or
                    target.get('session')!=value['session']):
                raise ValueError('Invalid gradient overlay target')
        if 'gradient_map_write' in value:
            if value['operation'] != 'set_label' or 'task_record' in value:
                raise ValueError('Invalid private map diagnostic journal')
            gradient_map_diagnostic.validated_record(value['gradient_map_write'],value['session'])
        if 'gradient_map_edit' in value:
            content=value['gradient_map_edit']
            target=content.get('target') if isinstance(content,dict) else None
            record=value.get('task_record',{})
            task_target={key:item for key,item in record.get('target',{}).items() if key!='instance_binding'}
            if (value['operation']!='set_label' or record.get('action')!=gradient_map.COMMAND or
                    task_target!=target or not target):
                raise ValueError('Invalid production Gradient Map journal')
            data={key:item for key,item in content.items() if key!='target'}
            if gradient_map.request_data(data,target,value['session'])!=content:
                raise ValueError('Invalid persisted Gradient Map draft')
        return folder

    def _validate_task_record(self, value):
        record=value['task_record']
        if (not isinstance(record,dict) or set(record)!=set(TASK_RECORD_FIELDS) or record['id']!=value['task_id'] or
                record['channel']!='uxp-local-files' or not isinstance(record['label'],str) or not 1<=len(record['label'])<=128 or
                not _milliseconds(record['elapsed_ms'])):
            raise ValueError('Invalid task recovery record')
        action=validate_command(record['action']).id
        if ((value['operation']=='new_document')!=(action=='document.recent') or value.get('smart_paste') and action!='pasteStyle' or
                value.get('layer_move_count') is not None and action!='layer.moveToTarget' or
                (action=='layer.arrange')!=('arrangement' in value) or
                action==gradient_map.COMMAND and 'gradient_map_edit' not in value):
            raise ValueError('Mismatched UXP task recovery action')
        _dated(record['created_at'])
        timeline=record['timeline']
        if not isinstance(timeline,list) or not 1<=len(timeline)<=16:
            raise ValueError('Invalid task recovery timeline')
        for phase in timeline:
            if (not isinstance(phase,dict) or set(phase)!=set(TASK_PHASE_FIELDS) or phase['state'] not in STATES or
                    not _milliseconds(phase['start_elapsed_ms']) or not _milliseconds(phase['duration_ms'])):
                raise ValueError('Invalid task recovery phase')
            _dated(phase['started_at'])
        target=record['target']
        if not isinstance(target,dict):raise ValueError('Invalid task recovery target')
        canonical=_journal_target(target,value['session'],capture=value.get('capture_current') is True,
            documents=_document_scope(value['operation'],action,target),
            allow_empty=_allows_empty_selection(value['operation'],action),collapse=action=='collapseGroups')
        if 'instance_binding' in target:canonical['instance_binding']=value['session']
        if canonical!=target:raise ValueError('Unrecognized task recovery target data')
        if len(json.dumps(record,ensure_ascii=False).encode('utf-8'))>65536:
            raise ValueError('Task recovery record exceeds the limit')

    def _task_record(self, request, task):
        action=task['action']
        if action not in _request_action(request) or task['state'] not in ('running','result-unknown'):
            raise ValueError('UXP task does not match its request')
        record={key:task[key] for key in TASK_RECORD_FIELDS}
        record['timeline']=[{key:phase[key] for key in TASK_PHASE_FIELDS} for phase in task['timeline']]
        session=request['session']
        original=task['target']
        direct=request.get('capture_current') is True
        documents=_document_scope(request['operation'],action,original)
        allow_empty=_allows_empty_selection(request['operation'],action)
        scope=dict(documents=documents,allow_empty=allow_empty,collapse=action=='collapseGroups')
        target=_journal_target(original,session,capture=direct,**scope)
        if direct:
            if request.get('capture_session')!=session or 'target' in request:
                raise ValueError('UXP deferred capture session changed')
        elif target!=_journal_target(request.get('target'),session,**scope):
            raise ValueError('UXP task target changed before publication')
        if 'instance_binding' in original:target['instance_binding']=session
        record['target']=target
        return record

    def matches_task(self, task, result=None):
        value=self.value
        record=value.get('task_record') if value else None
        if not record:return True
        if any(task.get(k)!=record[k] for k in ('id','action','label','channel','created_at')):return False
        try:
            target=task.get('target')
            direct=value.get('capture_current') is True
            if direct and task['state']=='succeeded' and result and result['phase']=='completed':
                # The original receipt, not the startup selection, binds a
                # task that was dispatched with capture_current.
                return target==captured_target(result,value['session'])
            return target==record['target']
        except (KeyError,ValueError):return False

    def begin(self, request, folder, task_id, *, task=None, require_effect_exit=False):
        if self.value or self.error or self.path.exists():
            raise RuntimeError('上一项 UXP 操作结果待核对，未提交新任务')
        value = {key: request[key] for key in ('id', 'session', 'operation')}
        if request.get('capture_current') is True:value['capture_current']=True
        if request.get('command')=='clipboard.smartPaste':value['smart_paste']=True
        if request.get('command')=='layer.thumbnail':value['thumbnail']=True
        if request.get('command')=='layer.moveToTarget':value['layer_move_count']=len(request['move']['source_ids'])
        if request.get('command')=='layer.arrange':
            value['arrangement']=dict(target=request['target'],revision=request['arrangement']['revision'],
                                      count=len(request['arrangement']['items']))
            managed=arrangement_mode(request['arrangement'])
            if managed:
                value['arrangement']['managed']=managed
        if request.get('command')=='gradient.effect':value['effect_gradient_target']=request['target']
        if require_effect_exit:value['require_effect_exit']=True
        if request.get('command')==gradient_map_diagnostic.COMMAND:
            value['gradient_map_write']=gradient_map_diagnostic.request_record(request)
        if request.get('command')==gradient_map.COMMAND:
            value['gradient_map_edit']=gradient_map.request_data(request.get('gradient_map'),request.get('target'),request['session'])
        if request.get('command') in ('shape.preview','shape.legacy.preview','layer.frame','text.proof'):value['preview_command']=request['command']
        value.update(schema=1, folder=str(folder), task_id=task_id,
                     submitted_at_ms=int(time.time()*1000))
        if task is not None:value['task_record']=self._task_record(request,task)
        # Store the exact canonical path that passed the storage checks.
        value['folder']=str(self.validate(value))
        if not self.path.parent.is_dir():self.path.parent.mkdir(parents=True, exist_ok=True)
        temporary = self.path.with_suffix('.tmp')
        try:
            with temporary.open('w', encoding='utf-8') as stream:
                stream.write(json.dumps(value, separators=(',', ':')))
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temporary, self.path)
        except BaseException:
            temporary.unlink(missing_ok=True)
            raise
        self.value = value

    def matches_disk(self):
        try:
            return (self.value is not None and self.path.stat().st_size <= 131072 and
                    json.loads(self.path.read_text('utf-8')) == self.value)
        except (OSError, ValueError):
            return False

    def clear(self):
        # Only after a proven terminal result and durable task history, or a
        # publication failure known to precede dispatch. Never erase on timeout.
        with self._execution_lock:
            value=self.value
            if value and not self.matches_disk():
                raise RuntimeError('原待核对记录已变化，停止清理')
            if self.path.exists(): self.path.unlink()
            self.value = None
            if value:
                try:(self.path.parent/('uxp-execution-exit-'+value['id']+'.json')).unlink(missing_ok=True)
                except OSError:
                    import logging
                    logging.warning('Could not remove completed execution receipt %s',value['id'],exc_info=True)
                if value.get('gradient_map_write'):
                    try:(Path(value['folder'])/('gradient-map-write-'+value['id']+'-permit.json')).unlink(missing_ok=True)
                    except OSError:pass  # An expired request-bound permit cannot authorize a new write.

    @staticmethod
    def _effect_exited(result):
        from .plugins import version
        marker=result.get('execution_exit')
        return (marker==gradient_map.MODAL_EXIT and type(marker['schema']) is int and marker['exited'] is True
                and version(result.get('probe_version'))>=(0,3,261))

    def read_result(self, allow_unknown=False):
        value = self.value
        if not value: return None
        try:
            path = Path(value['folder']) / ('result-'+value['id']+'.json')
            # One bounded handle for both the limit and the bytes. A file
            # that grows during publication cannot outrun a prior stat.
            limit=512*1024 if value.get('thumbnail') is True else 65536
            with path.open('rb') as stream:
                raw=stream.read(limit+1)
            if not raw or len(raw)>limit:return None
            result = json.loads(raw.decode('utf-8-sig'))
            if not isinstance(result, dict): return None
            if any(result.get(key) != value[key] for key in ('id', 'session', 'operation')):
                return None
            if result.get('schema') != 1 or result.get('phase') not in ('completed', 'failed'):
                return None
            # Older Photoshop can drop custom Error fields across executeAsModal.
            # This exact plugin-generated failure explicitly means rollback was
            # not verified. Preserve the receipt bytes and fail closed locally.
            uncertain = result.get('result_unknown') or (result.get('phase') == 'failed' and
                result.get('error') in ('预览回滚结果待核对', 'Error: 预览回滚结果待核对'))
            if value.get('require_effect_exit') or 'arrangement' in value:
                rejected=(result['phase']=='failed' and result.get('not_executed') is True and
                          result.get('result_unknown') is False and result.get('result') is None and
                          result.get('error')=='请求在执行前已过期；未修改 Photoshop')
                if not rejected and (not self._effect_exited(result) or
                        result.get('result_unknown',False) is not False or
                        result['phase']=='failed' and result.get('result_unknown') is not False):
                    uncertain=True
            if 'arrangement' in value and result['phase']=='completed':
                proof=result.get('result')
                expected=value['arrangement']
                if (not isinstance(proof,dict) or proof.get('verified') is not True
                        or proof.get('revision')!=expected['revision']
                        or type(proof.get('document_id')) is not int
                        or proof['document_id']!=expected['target']['document_id']
                        or type(proof.get('count')) is not int or proof['count']!=expected['count']
                        or not arrangement_group_matches(proof,expected['target'],expected.get('managed'))):
                    uncertain=True
                    result={**result,'error':'阵列记录与读回结果不符，保留原请求'}
            if value.get('layer_move_count') is not None and result.get('phase')=='completed':
                move=result.get('result')
                if (not isinstance(move,dict) or move.get('verified') is not True or type(move.get('count')) is not int or
                        move['count']!=value['layer_move_count']):
                    uncertain=True
                    result={**result,'error':'移动结果缺少有效的整树核验，保留原请求'}
            if value.get('capture_current') and result.get('phase')=='completed':
                try:
                    target=captured_target(result,value['session'])
                    if value.get('smart_paste'):checked_clipboard_reply('pasteStyle',result.get('result'),target)
                except ValueError:
                    uncertain=True
                    error=('粘贴目标或结果收据不完整；结果待核对' if value.get('smart_paste') else
                           'UXP 原操作已返回，但固定目标收据不完整；结果待核对')
                    result={**result,'error':error}
            if value.get('smart_paste') and result.get('phase')=='failed' and (
                    type(result.get('result_unknown')) is not bool or
                    'not_executed' in result and result['not_executed'] is not True):
                uncertain=True
                result={**result,'error':'粘贴失败缺少可核对的执行状态；结果待核对'}
            if value.get('effect_gradient_target') and result.get('phase')=='completed':
                proof=result.get('result')
                if (not isinstance(proof,dict) or proof.get('verified') is not True or
                        type(proof.get('count')) is not int or proof['count'] not in (0,1) or
                        type(proof.get('placement_moves')) is not int or proof['placement_moves']!=0 or
                        proof.get('target')!=value['effect_gradient_target']):
                    uncertain=True
                    result={**result,'error':'叠加渐变缺少固定目标读回收据，保留原请求'}
            if value.get('gradient_map_write') and not gradient_map_diagnostic.validated_terminal(result,value['gradient_map_write']):
                uncertain=True
                result={**result,'error':'渐变映射缺少完整的固定目标写入或回滚收据，保留原请求'}
            if value.get('gradient_map_edit') and not gradient_map.terminal(result,value['gradient_map_edit']):
                uncertain=True
                result={**result,'error':'渐变映射的单步写入或回滚尚待核对，保留原请求'}
            if uncertain:
                if not allow_unknown: return None
                result = {**result, 'result_unknown':True}
            if result['phase'] == 'completed' and not isinstance(result.get('result'), dict):
                return None
            if result['phase'] == 'failed' and not isinstance(result.get('error'), str):
                return None
            return result
        except (OSError, ValueError, TypeError):
            return None

    def execution_has_exited(self, native_returned=False):
        with self._execution_lock:
            return self._execution_has_exited(native_returned)

    def _execution_has_exited(self, native_returned=False):
        """Independent host-exit evidence; never clears pending or changes outcome.

        A JSX receipt is written before DoJavaScript returns, so it alone is
        insufficient. Modern UXP explicitly attests that its awaited modal
        call exited. Only the original final receipt is read, never the host.
        """
        value=self.value
        if not value or self.error:return False
        if value.get('require_effect_exit') or 'arrangement' in value:
            result=self.read_result(allow_unknown=True)
            return bool(result and self._effect_exited(result))
        command=value.get('preview_command')
        if command not in ('shape.preview','shape.legacy.preview','layer.frame','text.proof'):return False
        identity={key:value[key] for key in ('id','session','operation')}
        engine='standalone-extendscript' if command=='shape.legacy.preview' else 'uxp-modal'
        path=self.path.parent/('uxp-execution-exit-'+value['id']+'.json')
        try:
            if path.stat().st_size<=4096:
                proof=json.loads(path.read_text('utf-8'))
                if (isinstance(proof,dict) and type(proof.get('schema')) is int and proof.get('schema')==1 and proof.get('exited') is True
                        and proof.get('engine')==engine and all(proof.get(k)==v for k,v in identity.items())):return True
        except (OSError,ValueError,TypeError):pass
        if command=='shape.legacy.preview':
            if native_returned is not True:return False
        else:
            response=self.read_result(allow_unknown=True)
            if response is None:return False
            from .plugins import version
            try:modern=version(response.get('probe_version'))>=(0,3,43)
            except (ValueError,TypeError):return False
            marker=response.get('execution_exit')
            if (not modern or not isinstance(marker,dict) or type(marker.get('schema')) is not int or marker.get('exited') is not True
                    or marker!={'schema':1,'engine':'uxp-modal','exited':True}):return False
        from .settings import atomic_json
        try:atomic_json(path,{**identity,'schema':1,'engine':engine,'exited':True})
        except OSError:return False
        return True

    def snapshot(self):
        if self.error: return {'active':True, 'state':'invalid', 'message':self.error}
        if not self.value: return {'active':False}
        value = self.value
        message = 'UXP 结果待核对，已阻止新操作；只读取原请求结果，不自动重发'
        session_current = False
        try:
            from .uxp_bridge import read_heartbeat
            heartbeat = read_heartbeat(Path(value['folder']))
            if not isinstance(heartbeat,dict):raise ValueError('Invalid heartbeat')
            if heartbeat.get('session') != value['session']:
                message = 'UXP 会话已改变，原任务结果尚未确认；保留记录，不自动重发'
            elif wall_time_ms(time.time)-heartbeat.get('plugin_time_ms', 0)>15000:
                message = 'UXP 通讯中断，等待原任务最终记录；不自动重发'
            else:
                session_current = True
        except (OSError, ValueError, TypeError):
            message = 'UXP 通讯不可用，等待原任务最终记录；不自动重发'
        exited=self.execution_has_exited()
        if exited:message='脚本已退出，PS可正常使用；恢复结果待核对，已暂停插件修改，不自动重发'
        result=self.read_result(allow_unknown=True)
        phase='awaiting-result' if exited else 'exit-unconfirmed'
        if result and result.get('result_unknown'):
            phase='result-unknown'
        elif result:
            phase='confirmed-failure' if result['phase']=='failed' else 'confirmed-success'
        return {'active':True, 'state':'checking', 'phase':phase, 'message':message,'execution_exited':exited,
                'task_id':value['task_id'], 'request_id':value['id'], 'session_current':session_current}
