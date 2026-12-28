"""Bounded task history with optional durable snapshots; never a replay queue."""
from collections import OrderedDict
from concurrent.futures import Future, ThreadPoolExecutor
from copy import deepcopy
from datetime import datetime, timezone
from pathlib import Path
import asyncio
import json
import logging
import os
import threading
import time
import uuid

from .settings import publish_json

STATES = {
    'queued':'排队中', 'waiting-photoshop':'等待 Photoshop', 'capturing':'读取目标',
    'running':'执行中', 'cancel-requested':'取消等待中', 'succeeded':'已完成',
    'failed':'失败', 'cancelled':'已取消', 'result-unknown':'结果未知',
}
TRANSITIONS = {
    'queued':{'capturing','cancelled','failed'},
    'capturing':{'running','cancel-requested','failed','cancelled'},
    'running':{'result-unknown','succeeded','failed','cancelled'},
    'cancel-requested':{'cancelled','failed'},
    'result-unknown':{'succeeded','failed'},
}


class TaskCancelled(RuntimeError):
    """Cancellation before any modifying script is dispatched."""


class TaskStore:
    # Keep short bursts together, with a bound for a continuously busy UI.
    write_delay = .2
    max_write_delay = 1.

    def __init__(self, limit=64, path=None):
        if type(limit) is not int or limit<1:
            raise ValueError('任务记录数量必须是正整数')
        self.limit = limit
        self.records = OrderedDict()
        self.on_change = None
        self.path = Path(path) if path else None
        self.persistence_error = ''
        self.writer = ThreadPoolExecutor(max_workers=1, thread_name_prefix='task-history') if self.path else None
        self.pending = None
        self._condition = threading.Condition()
        self._closed = False
        self._revision = self._written = 0
        self._pending_records = ()
        self._batch_started = None
        self._write_at = 0.
        self._flush_waiters = []
        if self.path:
            self._restore()

    def _restore(self):
        if not self.path.exists():return
        try:
            data = json.loads(self.path.read_text(encoding='utf-8'))
            if data.get('protocol_version') != 1:raise ValueError('不支持的任务记录版本')
            records = OrderedDict()
            for item in reversed(data['items']):
                if (not isinstance(item.get('id'), str) or not item['id'] or
                        item['id'] in records or item.get('state') not in STATES):
                    raise ValueError('无效任务记录')
                item.pop('state_label', None)
                item.pop('pre_dispatch', None)
                item['restored'] = True
                # An old COM instance cannot be queried reliably after restart.
                # Never infer success or resubmit a modifying command.
                if item['state'] in TRANSITIONS or item['state'] in ('queued','waiting-photoshop'):
                    item.setdefault('previous_state', item['state'])
                    item['state'] = 'result-unknown'
                    item['error'] = '服务已重启，无法确认上次任务结果；请检查 Photoshop，勿重复执行'
                item['_started'] = None
                records[item['id']] = item
            with self._condition:
                self.records = records
                self._trim_history()
                self._persist()
        except Exception as exc:
            self.persistence_error = '任务记录读取失败：' + str(exc)
            logging.exception('Task history restore failed')

    def _write(self, data):
        self.path.parent.mkdir(parents=True, exist_ok=True)
        temporary = self.path.with_suffix(self.path.suffix + '.tmp')
        try:
            with temporary.open('w', encoding='utf-8') as stream:
                # Encode the bounded snapshot once instead of holding the GIL
                # across thousands of tiny writes during a shortcut burst.
                stream.write(json.dumps(data, ensure_ascii=False, separators=(',', ':')))
                stream.flush()
                os.fsync(stream.fileno())
            publish_json(temporary, self.path)
        finally:
            try:temporary.unlink(missing_ok=True)
            except OSError:logging.warning('Could not clean task history staging file', exc_info=True)

    def _persist(self):
        if not self.writer or self.persistence_error:return
        # Called under the condition lock. Records are replaced on update, so
        # the writer owns a stable set of references without copying UI history.
        self._revision += 1
        self._pending_records = tuple(reversed(self.records.values()))
        now = time.monotonic()
        if self._batch_started is None:self._batch_started = now
        self._write_at = min(now+self.write_delay, self._batch_started+self.max_write_delay)
        if self.pending is None:self.pending = self.writer.submit(self._write_pending)
        self._condition.notify()

    def _write_pending(self):
        while True:
            with self._condition:
                if self._written == self._revision:
                    self._pending_records = ()
                    self.pending = None
                    return
                delay = self._write_at-time.monotonic()
                if delay>0 and not self._flush_waiters:
                    self._condition.wait(delay)
                    continue
                revision, records = self._revision, self._pending_records
                self._batch_started = None
            try:
                items = [self._item(record, copy_details=False) for record in records]
                self._write(self._snapshot(items, ''))
            except Exception as exc:
                logging.exception('Task history persistence failed')
                with self._condition:
                    self.persistence_error = '任务记录保存失败：' + str(exc)
                    waiters, self._flush_waiters = self._flush_waiters, []
                    self.pending = None
                for _, waiter in waiters:waiter.set_exception(RuntimeError(self.persistence_error))
                return
            with self._condition:
                self._written = revision
                finished = [waiter for requested, waiter in self._flush_waiters if requested<=revision]
                self._flush_waiters = [(requested, waiter) for requested, waiter in self._flush_waiters if requested>revision]
            for waiter in finished:waiter.set_result(None)

    async def flush(self):
        """Make the latest requested snapshot durable, even during a burst."""
        with self._condition:
            if self.persistence_error:raise RuntimeError(self.persistence_error)
            if self._written == self._revision:return
            waiter = Future()
            self._flush_waiters.append((self._revision, waiter))
            self._condition.notify()
        completion = asyncio.wrap_future(waiter)
        try:await asyncio.shield(completion)
        except asyncio.CancelledError:
            # The barrier still runs. Observe a later I/O error if its caller
            # no longer awaits it; the store also retains the error for flush.
            completion.add_done_callback(lambda done: None if done.cancelled() else done.exception())
            raise

    def check_persistence(self):
        with self._condition:
            if self.persistence_error:raise RuntimeError(self.persistence_error)

    def restore_uxp_task(self, task):
        """Restore the original row supplied by a validated pending journal."""
        with self._condition:
            if not self.path or self.persistence_error or task['id'] in self.records:return False
            record=deepcopy(task)
            record.update(state='result-unknown',restored=True,previous_state='running',_started=None,
                error='服务已重启，等待原 UXP 请求结果；勿重复执行')
            self._changed(record['id'], record)
        return True

    async def close(self):
        with self._condition:self._closed = True
        try:await self.flush()
        finally:
            if self.writer:self.writer.shutdown(wait=False)

    def create(self, action, label, state='capturing', *, persist=True, **details):
        task_id = uuid.uuid4().hex
        record = {
            'id':task_id, 'action':action, 'label':label, 'channel':getattr(self,'channel','com-jsx'),
            'state':state, 'created_at':datetime.now(timezone.utc).isoformat(),
            '_started':time.monotonic(), 'elapsed_ms':0,
            **deepcopy(details),
        }
        record['timeline'] = [{'state':state, 'started_at':record['created_at'], 'start_elapsed_ms':0, 'duration_ms':0}]
        with self._condition:self._changed(task_id, record, persist)
        self._notify(record)
        return task_id

    def update(self, task_id, state, *, persist=True, **details):
        with self._condition:
            record = self._updated(self.records[task_id], state, details)
            self._changed(task_id, record, persist)
        self._notify(record)

    def _updated(self, previous, state, details):
        if previous.get('restored'):raise ValueError('历史任务只读，不能重新执行或更改结果')
        old = previous['state']
        cancelling_before_submit = (old == 'running' and state == 'cancel-requested'
                                    and previous.get('pre_dispatch') is True)
        if state != old and state not in TRANSITIONS.get(old, set()) and not cancelling_before_submit:
            raise ValueError(f'Invalid task transition: {old} -> {state}')
        elapsed = round((time.monotonic()-previous['_started'])*1000)
        record = dict(previous)
        if state != old:
            record.pop('pre_dispatch', None)
            timeline = previous['timeline']
            last = timeline[-1]
            record['timeline'] = [*timeline[:-1], {**last,'duration_ms':max(0, elapsed-last['start_elapsed_ms'])},
                {'state':state, 'started_at':datetime.now(timezone.utc).isoformat(), 'start_elapsed_ms':elapsed, 'duration_ms':0}]
        record.update(deepcopy(details), state=state, elapsed_ms=elapsed)
        return record

    def _trim_history(self):
        # The display limit cannot dispose of a pending identity or a result
        # that still needs evidence. Keep such rows beyond the recent window.
        if len(self.records) <= self.limit:
            return
        for key in list(self.records)[:-self.limit]:
            if self.records[key]['state'] in ('succeeded','failed','cancelled'):
                del self.records[key]

    def _changed(self, task_id, record, persist=True):
        if self._closed:raise RuntimeError('任务记录已关闭')
        record['updated_at'] = datetime.now(timezone.utc).isoformat()
        prior = self.records.get(task_id)
        self.records[task_id] = record
        if prior and prior['state'] != record['state'] and len(self.records) > self.limit:
            # A late terminal receipt must be persisted before a caller can
            # release its pending journal. Keep it in the recent window.
            self.records.move_to_end(task_id)
        self._trim_history()
        logging.info('Task state: id=%s action=%s state=%s elapsed_ms=%s',
                     task_id, record['action'], record['state'], record['elapsed_ms'])
        if persist:self._persist()

    def _notify(self, record):
        if self.on_change:
            try:self.on_change(self._item(record))
            except Exception:logging.exception('Task status notification failed')

    def confirm_uxp_result(self, task_id, state, **details):
        """Record evidence after restart, without making history executable."""
        with self._condition:
            previous = self.records[task_id]
            if previous.get('channel') != 'uxp-local-files' or previous['state'] != 'result-unknown' or state not in ('succeeded', 'failed'):
                raise ValueError('Only an unknown UXP result can be confirmed')
            if previous.get('restored'):
                elapsed = previous.get('elapsed_ms', 0)
                record = {**previous,'timeline':[*previous.get('timeline', []),
                    {'state':state, 'started_at':datetime.now(timezone.utc).isoformat(), 'start_elapsed_ms':elapsed, 'duration_ms':0}]}
                record.update(deepcopy(details), state=state)
            else:record = self._updated(previous, state, details)
            self._changed(task_id, record)
        self._notify(record)

    def get(self, task_id):
        with self._condition:
            if not isinstance(task_id,str) or task_id not in self.records:
                raise ValueError('未找到当前服务会话中的任务')
            record = self.records[task_id]
        return self._item(record)

    def cancel_requested(self, task_id):
        # Avoid copying large targets and timelines at every safe point.
        with self._condition:
            return self.records[task_id].get('cancel_requested') is True

    def preparing(self, task_id):
        with self._condition:
            return self.records.get(task_id, {}).get('pre_dispatch') is True

    def _item(self, record, *, copy_details=True):
        if copy_details:record = deepcopy(record)
        else:
            record = dict(record)
            if 'timeline' in record:record['timeline'] = [dict(phase) for phase in record['timeline']]
        started=record.pop('_started')
        if started is not None and record['state'] in TRANSITIONS:
            record['elapsed_ms']=round((time.monotonic()-started)*1000)
        record['state_label']=('提交前核验' if record['state']=='running' and record.get('pre_dispatch') is True
                               and started is not None else STATES[record['state']])
        for index, phase in enumerate(record.get('timeline', [])):
            phase['state_label'] = STATES[phase['state']]
            phase['active'] = started is not None and record['state'] in TRANSITIONS and index == len(record['timeline'])-1
            if phase['active']:
                phase['duration_ms'] = max(0, record['elapsed_ms']-phase['start_elapsed_ms'])
        return record

    def snapshot(self):
        with self._condition:
            records, error = tuple(reversed(self.records.values())), self.persistence_error
        return self._snapshot([self._item(record) for record in records], error)

    def _snapshot(self, items, error):
        return {'protocol_version':1, 'persistent':bool(self.path), 'persistence_error':error, 'limit':self.limit,
                'states':dict(STATES), 'items':items}
