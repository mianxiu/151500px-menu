"""Exercise the real bridge queue and journal with a strictly local fake host."""
import argparse
import asyncio
import gc
import json
import tempfile
import threading
import time
import tracemalloc
from collections import Counter
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from backend.operation_target import CAPTURE_SCRIPT
from backend.photoshop_bridge import PhotoshopBridge
from backend.tasks import TaskCancelled, TaskStore
from backend.version import APP_VERSION
from tools.task_history_bench import handles


def tracked_backend_bytes():
    # Also sample the bridge and journal separately from asyncio, Python
    # runtime caches and the ever-growing list of benchmark samples.
    modules = Path(__file__).resolve().parents[1] / 'backend'
    snapshot = tracemalloc.take_snapshot().filter_traces([
        tracemalloc.Filter(True, str(modules / '*.py'))
    ])
    return sum(trace.size for trace in snapshot.traces)


class QueueProbe(PhotoshopBridge):
    def __init__(self, path):
        super().__init__(task_history=path)
        self.host = SimpleNamespace(Documents=SimpleNamespace(Count=1))
        self.reads = 0

    def _application(self):
        return self.host

    def read_target(self, app, script):
        if app is not self.host or script != CAPTURE_SCRIPT:
            raise RuntimeError('Unexpected host or script')
        self.reads += 1
        return json.dumps(self.target)

    def _execute(self, action):
        if self._captured_app is not self.host or self._captured_target != self.target:
            raise RuntimeError('Stale capture reached dispatch')
        self.writes.append((self._active_task_id, action))
        # The host can change under a queued task despite a valid cached status.
        if action == 'color':
            if self.case == 'document':
                self.target['document_id'] += 1
            elif self.case == 'selection':
                self.target.update(active_layer_id=8, layer_ids=[8])
        return 'done'

    async def exercise(self, index, case):
        self.case, self.writes = case, []
        self.target = dict(document_id=index+1, active_layer_id=7, layer_ids=[7])
        self.cached_status = dict(connected=True, document=dict(self.target))
        queued = []

        async def ready(_):
            for action in ('moveToTop', 'moveToBottom'):
                task = asyncio.create_task(self.execute(action, enqueue=True))
                queued.append(task)
                await asyncio.sleep(0)
                if task.done():
                    await task
                    raise RuntimeError('Dispatched before owner')
            if len(self._queue) != 2:
                raise RuntimeError('Missing queued command')
            if case == 'cancel':
                middle = self._queue[0]
                self.request_cancel(middle)
                self.request_cancel(middle)

        try:
            first = await self.execute('color', before_dispatch=ready, enqueue=True)
        finally:
            results = await asyncio.gather(*queued, return_exceptions=True)
        expected = [(first['task_id'], 'color')]
        for action, result in zip(('moveToTop', 'moveToBottom'), results):
            skip = case in ('document', 'selection') or (case == 'cancel' and action == 'moveToTop')
            if skip:
                if not isinstance(result, TaskCancelled):
                    raise RuntimeError(f'{case} allowed an unexpected result: {result}')
            elif isinstance(result, BaseException):
                raise result
            else:
                expected.append((result['task_id'], action))
        if self.writes != expected or len(set(key for key, _ in expected)) != len(expected):
            raise RuntimeError('Out-of-order or duplicate dispatch')
        if self.busy or self._queue:
            raise RuntimeError('Unreleased queue slot')
        return len(expected)


async def run(path, rounds):
    start = time.perf_counter()
    bridge = QueueProbe(path)
    counts, samples = Counter(), []
    writes = 0
    try:
        with patch('backend.photoshop_bridge.read_script', bridge.read_target):
            for i in range(rounds):
                case = ('normal', 'cancel', 'document', 'selection')[i % 4]
                writes += await bridge.exercise(i, case)
                counts[case] += 1
                if (i+1) % 100 == 0 or i+1 == rounds:
                    await bridge.tasks.flush()
                    await asyncio.sleep(0)
                    gc.collect()
                    samples.append(dict(round=i+1, handles=handles(), threads=threading.active_count(),
                                        python_bytes=tracemalloc.get_traced_memory()[0],
                                        backend_bytes=tracked_backend_bytes(), records=len(bridge.tasks.records),
                                        journal_bytes=path.stat().st_size))
            expected_reads = rounds + counts['normal']*2 + counts['cancel'] + counts['document'] + counts['selection']
            if bridge.reads != expected_reads:
                raise RuntimeError('Unexpected number of target reads')
            saved = [(x['id'], x['state']) for x in bridge.tasks.snapshot()['items']]
    finally:
        await bridge.close()
    restored = TaskStore(path=path)
    try:
        items = restored.snapshot()['items']
        if (len(items) != min(restored.limit, rounds*3) or
                [(x['id'], x['state']) for x in items] != saved or
                any(not x.get('restored') or x['state'] not in ('succeeded', 'cancelled') for x in items)):
            raise RuntimeError('Unexpected history after reopening')
    finally:
        await restored.close()
    return dict(version=APP_VERSION, host='simulated', cases=counts, tasks=rounds*3, writes=writes,
                reads=bridge.reads, seconds=round(time.perf_counter()-start, 3), samples=samples)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--rounds', type=int, default=1200)
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error('--rounds must be positive')
    with tempfile.TemporaryDirectory(prefix='task-queue-bench-') as directory:
        tracemalloc.start()
        print(json.dumps(asyncio.run(run(Path(directory) / 'history.json', args.rounds)), indent=2))
