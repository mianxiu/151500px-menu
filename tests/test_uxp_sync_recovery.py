import json
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest.mock import patch

from backend.desktop import Desktop
from backend.uxp_bridge import UxpTransport


class _DummyWake:
    def __init__(self):
        self.events = 0
        self.followed = []

    def set(self):
        self.events += 1

    def follow(self, folder):
        self.followed.append(folder)


class _DummyPanelContext:
    def __init__(self, kind='layers', input_focused=False):
        self.current = {'kind': kind, 'input_focused': input_focused}


def _make_desktop():
    d = Desktop.__new__(Desktop)
    d.window_lock = threading.RLock()
    d.stop = threading.Event()
    d.visible = True
    d.menu_epoch = 7
    d.menu_tools_active = False
    d.clipboard_epoch = None
    d.menu_context_pending = None
    d.menu_context_active = None
    d.menu_context_delivery = {'phase': 'idle'}
    d._menu_context_file_cache = None
    d.menu_layer_context = None
    d.color_editor_active = False
    d.panel_context = _DummyPanelContext('layers')
    d.layer_wake = _DummyWake()
    d.sent_events = []
    d.cancelled = []
    d.packets = []
    d._send_menu_event = lambda ev: d.sent_events.append(ev)
    d.menu_context_canceller = lambda req: d.cancelled.append(req)
    d._scope = lambda: True
    d._menu_packet = lambda tag, payload: (d.packets.append((tag, json.loads(payload.decode('utf-8')))), True)[1]
    d._native_config = lambda: None
    return d


class UxpSyncRecoveryTests(unittest.TestCase):
    def test_menu_binding_rediscovers_after_stale_cache(self):
        t = UxpTransport.__new__(UxpTransport)
        calls = {'pub': 0, 'hb': 0}
        f_old = Path('C:/fake/old')
        f_new = Path('C:/fake/new')

        def fake_pub():
            calls['pub'] += 1
            if calls['pub'] == 1:
                return f_old, None, 'stale-session'
            return f_new, {'session': 'fresh-session', 'probe_version': '0.3.291'}, None

        def fake_hb(folder, session):
            calls['hb'] += 1
            raise RuntimeError('Photoshop UXP 会话未就绪或已改变；未发布请求')

        t._publication = fake_pub
        t._publication_heartbeat = fake_hb
        folder, hb = t.menu_binding()
        self.assertEqual(folder, f_new)
        self.assertEqual(hb['session'], 'fresh-session')
        self.assertEqual(calls['pub'], 2)
        self.assertEqual(calls['hb'], 1)

    def test_publish_error_retries_once_then_emits_failed_state(self):
        d = _make_desktop()
        attempts = {'n': 0}

        def failing_requester(epoch, **kwargs):
            attempts['n'] += 1
            raise RuntimeError('UXP 未就绪')

        d.menu_context_requester = failing_requester
        d.menu_context_pending = {'epoch': 7, 'unpublished': True, 'deadline': time.monotonic() + 10}

        # Attempt 0 fails -> schedules 1 bounded retry and notifies MenuHost
        d._publish_menu_context()
        self.assertEqual(attempts['n'], 1)
        self.assertIsNotNone(d.menu_context_pending)
        self.assertEqual(d.menu_context_pending['attempt'], 1)
        self.assertEqual(d.sent_events[-1]['type'], 'menu.context.state')
        self.assertEqual(d.sent_events[-1]['phase'], 'retrying')
        self.assertFalse(d.sent_events[-1]['retryable'])

        # Fast-forward backoff and let attempt 1 fail -> emits retryable failed state
        d.menu_context_pending['not_before'] = time.monotonic() - 1
        d._publish_menu_context()
        self.assertEqual(attempts['n'], 2)
        self.assertIsNone(d.menu_context_pending)
        self.assertEqual(d.menu_context_delivery['phase'], 'publish-failed')
        self.assertEqual(d.sent_events[-1]['phase'], 'failed')
        self.assertTrue(d.sent_events[-1]['retryable'])

    def test_uxp_error_phase_triggers_fast_retry_and_surfaces_error(self):
        d = _make_desktop()
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            req1 = {
                'id': 'a' * 32,
                'session': 'sess-1',
                'folder': folder,
                'epoch': 7,
                'attempt': 0,
                'deadline': time.monotonic() + 10,
                'ack_deadline': time.monotonic() + 2.5,
            }
            d.menu_context_pending = req1
            d.menu_context_active = req1
            (folder / 'menu-context-result.json').write_text(json.dumps({
                'schema': 1,
                'session': 'sess-1',
                'menu_request_id': 'a' * 32,
                'menu_phase': 'error',
                'error': 'Modal dialog open',
            }), 'utf-8')

            d._finish_menu_context()
            self.assertEqual(d.menu_context_delivery['phase'], 'retrying')
            self.assertEqual(d.menu_context_pending['attempt'], 1)
            self.assertEqual(d.sent_events[-1]['phase'], 'retrying')

            # Superseded read-only ID gets cancelled cleanly
            d._cancel_closed_menu_context()
            self.assertEqual(len(d.cancelled), 1)
            self.assertEqual(d.cancelled[0]['id'], 'a' * 32)

            # Second attempt also gets error -> surfaces retryable error immediately
            req2 = {
                'id': 'b' * 32,
                'session': 'sess-1',
                'folder': folder,
                'epoch': 7,
                'attempt': 1,
                'deadline': time.monotonic() + 6,
                'ack_deadline': time.monotonic() + 6,
            }
            d.menu_context_pending = req2
            (folder / 'menu-context-result.json').write_text(json.dumps({
                'schema': 1,
                'session': 'sess-1',
                'menu_request_id': 'b' * 32,
                'menu_phase': 'error',
                'error': 'Modal dialog open',
            }), 'utf-8')
            d._finish_menu_context()
            self.assertIsNone(d.menu_context_pending)
            self.assertEqual(d.menu_context_delivery['phase'], 'error')
            self.assertEqual(d.sent_events[-1]['phase'], 'failed')
            self.assertIn('Modal dialog open', d.sent_events[-1]['message'])
            self.assertTrue(d.sent_events[-1]['retryable'])

    def test_unacknowledged_ack_stall_retries_and_manual_retry_respects_epoch(self):
        d = _make_desktop()
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            stalled = {
                'id': 'c' * 32,
                'session': 'sess-1',
                'folder': folder,
                'epoch': 7,
                'attempt': 0,
                'deadline': time.monotonic() + 9,
                'ack_deadline': time.monotonic() - 0.1,
            }
            d.menu_context_pending = stalled
            d.menu_context_active = stalled
            d._finish_menu_context()
            self.assertEqual(d.menu_context_delivery['phase'], 'retrying')
            self.assertEqual(d.menu_context_delivery['reason'], 'ack-timeout')
            self.assertEqual(d.menu_context_pending['attempt'], 1)

            # Manual retry with wrong epoch is rejected; matching epoch arms a fresh read
            d.menu_context_requester = lambda epoch, **kw: None
            self.assertFalse(d.retry_menu_context(epoch=6))
            self.assertTrue(d.retry_menu_context(epoch=7))
            self.assertEqual(d.menu_context_delivery['phase'], 'manual-retry')
            self.assertTrue(d.menu_context_pending['unpublished'])
            self.assertEqual(d.sent_events[-1]['phase'], 'reading')


if __name__ == '__main__':
    unittest.main()
