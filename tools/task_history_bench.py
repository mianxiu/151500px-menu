"""Exercise TaskStore on its own temporary journal. No host or plugin required."""
import asyncio
import ctypes
import gc
import json
import os
import tempfile
import threading
import time
import tracemalloc
from pathlib import Path

from backend.tasks import TaskStore
from backend.version import APP_VERSION


def handles():
    if os.name != 'nt':
        return None
    count = ctypes.c_ulong()
    if not ctypes.windll.kernel32.GetProcessHandleCount(ctypes.c_void_p(-1), ctypes.byref(count)):
        raise ctypes.WinError()
    return count.value


async def run(path):
    rounds, transactions = 60, 1000
    start = time.perf_counter()
    samples = []
    # One old pending request must survive all newer, completed operations.
    store = TaskStore(path=path)
    store.channel = 'uxp-local-files'
    original = store.create('gradient.effect', '渐变', target={'document_id': 7})
    store.update(original, 'running', request_id='test-interrupted')
    await store.close()
    for n in range(rounds):
        store = TaskStore(path=path)
        try:
            previous = store.get(original)
            if (previous['state'], previous['request_id'], previous['target']) != (
                    'result-unknown', 'test-interrupted', {'document_id': 7}):
                raise RuntimeError('Lost the original request on restart')
            if not previous['restored']:
                raise RuntimeError('Unexpected executable operation on restart')
            observed = set()
            for i in range(transactions):
                task = store.create('label', '标签')
                if task == original or task in observed:
                    raise RuntimeError('Repeated task ID')
                observed.add(task)
                if i % 4 == 0:
                    store.update(task, 'cancel-requested')
                    store.update(task, 'cancelled')
                else:
                    store.update(task, 'running')
                    store.update(task, 'succeeded' if i % 4 != 1 else 'failed')
                if (i + 1) % 100 == 0:
                    await asyncio.gather(store.flush(), store.flush())
            if len(store.snapshot()['items']) != store.limit + 1:
                raise RuntimeError('Unexpected journal size')
            if n == rounds - 1:
                store.confirm_uxp_result(original, 'failed', error='test-only late result')
                try:
                    store.confirm_uxp_result(original, 'succeeded')
                except ValueError:
                    pass
                else:
                    raise RuntimeError('Second incompatible result accepted')
        finally:
            await store.close()
        del observed, previous, store
        # close() intentionally lets the worker finish asynchronously. A sample
        # taken before it exits includes the last serialized journal and handles.
        until = time.monotonic() + 2
        while any(t.name.startswith('task-history') for t in threading.enumerate()):
            if time.monotonic() > until:
                raise RuntimeError('Journal writer is still running after close')
            await asyncio.sleep(.005)
        await asyncio.sleep(0)
        gc.collect()
        if n in (0, 1) or (n + 1) % 5 == 0:
            samples.append(dict(round=n + 1, handles=handles(), threads=threading.active_count(),
                                python_bytes=tracemalloc.get_traced_memory()[0], journal_bytes=path.stat().st_size))
    restored = TaskStore(path=path)
    try:
        if restored.get(original)['state'] != 'failed' or len(restored.snapshot()['items']) != restored.limit:
            raise RuntimeError('Late result not preserved at normal history size')
    finally:
        await restored.close()
    return dict(version=APP_VERSION, transactions=rounds * transactions, rounds=rounds,
                seconds=round(time.perf_counter() - start, 3), samples=samples)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='task-history-bench-') as directory:
        tracemalloc.start()
        print(json.dumps(asyncio.run(run(Path(directory) / 'history.json')), indent=2))
