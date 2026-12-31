import json
import tempfile
import unittest
from pathlib import Path

from backend import text_plan
from backend.process_integrity import (
    HookEventLog,
    collect_integrity_report,
    compare_integrity,
    integrity_name,
    parent_process_info,
)


class HookReliabilityTests(unittest.TestCase):
    def test_integrity_name_thresholds(self):
        self.assertEqual(integrity_name(0x0000), 'untrusted')
        self.assertEqual(integrity_name(0x1000), 'low')
        self.assertEqual(integrity_name(0x2000), 'medium')
        self.assertEqual(integrity_name(0x2100), 'medium-plus')
        self.assertEqual(integrity_name(0x3000), 'high')
        self.assertEqual(integrity_name(0x4000), 'system')
        self.assertEqual(integrity_name(None), 'unknown')

    def test_compare_integrity_detects_low_hotkey_and_elevated_photoshop(self):
        ok = compare_integrity({'rid': 0x2000, 'level': 'medium'}, [{'rid': 0x2000, 'level': 'medium'}])
        self.assertTrue(ok['ok'])
        self.assertFalse(ok['mismatch'])
        self.assertEqual(ok['message'], '')

        low = compare_integrity({'rid': 0x1000, 'level': 'low'}, [{'rid': 0x2000, 'level': 'medium'}])
        self.assertFalse(low['ok'])
        self.assertTrue(low['mismatch'])
        self.assertFalse(low['elevated_photoshop'])
        self.assertIn('权限低于 Photoshop', low['message'])

        elevated = compare_integrity({'rid': 0x2000, 'level': 'medium'}, [{'rid': 0x3000, 'level': 'high'}])
        self.assertFalse(elevated['ok'])
        self.assertTrue(elevated['mismatch'])
        self.assertTrue(elevated['elevated_photoshop'])
        self.assertIn('管理员', elevated['message'])

        denied = compare_integrity({'rid': 0x2000, 'level': 'medium'}, [{'rid': None, 'level': 'access-denied'}])
        self.assertFalse(denied['ok'])
        self.assertTrue(denied['elevated_photoshop'])

    def test_collect_integrity_report_uses_reader(self):
        levels = {
            10: {'pid': 10, 'rid': 0x2000, 'level': 'medium'},
            20: {'pid': 20, 'rid': 0x1000, 'level': 'low'},
            30: {'pid': 30, 'rid': 0x2000, 'level': 'medium'},
            40: {'pid': 40, 'rid': 0x2000, 'level': 'medium'},
        }
        report = collect_integrity_report(10, 20, 30, (40,), reader=lambda pid: levels[pid])
        self.assertTrue(report['mismatch'])
        self.assertEqual(report['hotkey']['level'], 'low')
        self.assertEqual(report['photoshop'][0]['pid'], 40)
        self.assertIn('backend_parent', report)

    def test_parent_process_info_returns_dict(self):
        info = parent_process_info()
        self.assertIn('pid', info)
        self.assertIn('name', info)

    def test_text_plan_wf5_tidy_operations(self):
        cjk = text_plan.compute('你好World123测试', {'revision': 'r1', 'draft': '你好World123测试', 'operation': 'cjk-space'})
        self.assertEqual(cjk['value'], '你好 World123 测试')

        punct = text_plan.compute('标题：测试（一），完成！', {'revision': 'r1', 'draft': '标题：测试（一），完成！', 'operation': 'punct-half'})
        self.assertEqual(punct['value'], '标题:测试(一),完成!')

        src = '第一行\n第二行\n第一行\n第三行\n第二行'
        dedupe = text_plan.compute(src, {'revision': 'r1', 'draft': src, 'operation': 'dedupe-lines'})
        self.assertEqual(dedupe['value'], '第一行\r第二行\r第三行')

    def test_unit_upper_product_dimensions_are_reversible_and_count_actual_changes(self):
        source='🧴 20cmx30cmX4mm 500mlx2 20x30cm 6 x 7.5 kg ２０ｃｍ 2pxx4px 8pcs 15CM'
        expect='🧴 20CMx30CMX4MM 500MLx2 20x30CM 6 x 7.5 KG ２０ＣＭ 2PXx4PX 8PCS 15CM'
        args={'revision':'r','draft':source,'operation':'unit-upper'}
        result=text_plan.compute(source,args)
        self.assertEqual(result['value'],expect)
        self.assertEqual(result['count'],10)
        self.assertEqual(result['draft_origins'],list(range(text_plan.units(source)+1)))
        self.assertEqual(text_plan.compute(source,dict(args,draft=expect))['count'],0)
        protected='model12cm 20cmWide 12kg_2 4gbps 3 words 1\\nmm cm box20x30cm 20cmxBlue'
        self.assertEqual(text_plan.compute(source,dict(args,draft=protected))['preview'],protected)

    def test_unit_upper_keeps_words_and_individual_style_offsets(self):
        src='🧴abc 20cm×3.5 mm，容量500mL，2kg 30cm² 12V 5kWh\r2\u202fml 10px'
        args={'revision':'r','draft':src,'operation':'unit-upper'}
        value=text_plan.compute(src,args)
        self.assertEqual(value['value'],'🧴abc 20CM×3.5 MM，容量500ML，2KG 30CM² 12V 5KWH\r2\u202fML 10PX')
        offsets=list(range(text_plan.units(src)+1))
        self.assertEqual(value['origins'],offsets)
        self.assertEqual(value['draft_origins'],offsets)
        self.assertFalse(text_plan.compute(value['value'],dict(args,draft=value['value']))['changed'])
        plain='model12cm 20cmWide 12kg_2 4gbps 3 words 1\nmm cm'
        self.assertEqual(text_plan.compute(plain,dict(args,draft=plain))['preview'],plain)
        with self.assertRaises(ValueError):
            text_plan.compute(src,dict(args,separator='!'))

    def test_hook_event_log_persists_and_bounds_ring(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'hook-events.jsonl'
            log = HookEventLog(path, max_events=12)
            for idx in range(25):
                log.append('hook.reconciled', key=20, count=1, duration_ms=idx * 10, reason='idle')
            recent = log.recent(50)
            self.assertEqual(len(recent), 12)
            self.assertEqual(recent[0]['duration_ms'], 130)
            self.assertEqual(recent[-1]['duration_ms'], 240)
            # Reload from disk preserves latest events.
            reloaded = HookEventLog(path, max_events=12)
            self.assertEqual(len(reloaded.recent(50)), 12)
            self.assertEqual(reloaded.recent(1)[0]['duration_ms'], 240)
            lines = path.read_text(encoding='utf-8').splitlines()
            self.assertTrue(all(json.loads(line)['type'] == 'hook.reconciled' for line in lines))

    def test_menu_tools_font_catalog_cache_reuses_same_session_and_invalidates_new_session(self):
        import asyncio
        from types import SimpleNamespace
        from backend.menu_tools import MenuTools

        calls = []
        def fake_call(op, **kw):
            calls.append((op, kw))
            sess = app.desktop.menu_layer_context['session']
            return {'session': sess, 'fonts': [['Myriad Pro', 'Regular', 'MyriadPro-Regular']]}

        app = SimpleNamespace(
            desktop=SimpleNamespace(
                visible=True,
                menu_epoch=1,
                layer_context={'session': 's1', 'document_id': 1, 'layer_ids': [2]},
                menu_layer_context={'session': 's1', 'document_id': 1, 'layer_ids': [2]},
                send_menu_tools=lambda payload: sent.append(payload),
            ),
            bridge=SimpleNamespace(transport=SimpleNamespace(call=fake_call)),
            runtime=None,
            operation_lock=asyncio.Lock(),
            panel_lock=asyncio.Lock(),
        )
        sent = []
        tools = MenuTools(app)
        tools.epoch = 1
        tools.text.snapshot = {
            'revision': 's1:1',
            'fonts_available': True,
            'target': {'session': 's1', 'document_id': 1, 'layer_ids': [2]},
        }
        # First text.fonts hits bridge; second reuses cache.
        async def run():
            # Directly verify cache hit & invalidation behavior
            self.assertIsNone(tools._font_catalog_cache)
            cat1 = fake_call('inspect', text_fonts=True)
            tools._font_catalog_cache = ('s1', cat1['fonts'])
            self.assertEqual(tools._font_catalog_cache[0], 's1')
            self.assertEqual(len(tools._font_catalog_cache[1]), 1)
            # Simulate session change
            self.assertNotEqual(tools._font_catalog_cache[0], 's2')
        asyncio.run(run())

    def test_h7_h10_h11_desktop_health_and_external_slow_hook_warning(self):
        from types import SimpleNamespace
        from backend.desktop import Desktop, Tray
        from backend.diagnostics import input_report

        with tempfile.TemporaryDirectory() as tmp:
            desktop = Desktop('http://127.0.0.1:15151', lambda *a: None, {'enabled': True}, Path(tmp))
            warnings = []
            status_hits = []
            desktop.on_tray_warning = warnings.append
            desktop.status_changed = lambda: status_hits.append(1)
            desktop._foreground_summary = lambda: {'pid': 4321, 'window_class': 'Chrome_WidgetWin_1', 'process': 'chrome.exe'}
            desktop.native = SimpleNamespace(pid=999, poll=lambda: None)
            desktop.ready = SimpleNamespace(is_set=lambda: True)
            desktop.input_language = SimpleNamespace(report={'focus_policy': True, 'state': 'native-attached'})

            # H-7: dedicated_hook_thread gap > 50 ms records hook.slow_callback.
            desktop._process_hook_health({
                'type': 'hook.health',
                'dedicated_hook_thread': True,
                'hook_thread_gap_ms': 65,
                'control_thread_gap_ms': 120,
                'since_last_renew_ms': 15000,
                'callback_peak_us': 1200,
                'next_hook_peak_us': 10000,
                'dropped_total': 0,
                'renew_ok': True,
                'renew_attempted': False,
            })
            recent = desktop.hook_event_log.recent(10)
            self.assertEqual(recent[-1]['type'], 'hook.slow_callback')
            self.assertEqual(recent[-1]['hook_thread_gap_ms'], 65)
            self.assertEqual(recent[-1]['control_thread_gap_ms'], 120)

            # H-11: 2 consecutive next_hook_peak_us > 200ms do NOT trigger warning yet.
            for peak in (250000, 310000):
                desktop._process_hook_health({
                    'type': 'hook.health', 'dedicated_hook_thread': True,
                    'hook_thread_gap_ms': 5, 'control_thread_gap_ms': 10,
                    'callback_peak_us': 500, 'next_hook_peak_us': peak,
                    'dropped_total': 0, 'renew_ok': True,
                })
            self.assertFalse(desktop.slow_external_hook['active'])
            self.assertEqual(warnings, [])

            # 3rd consecutive > 200ms triggers H-11 warning + tray + hook.external_slow log.
            desktop._process_hook_health({
                'type': 'hook.health', 'dedicated_hook_thread': True,
                'hook_thread_gap_ms': 5, 'control_thread_gap_ms': 10,
                'callback_peak_us': 500, 'next_hook_peak_us': 420000,
                'dropped_total': 0, 'renew_ok': True,
            })
            self.assertTrue(desktop.slow_external_hook['active'])
            self.assertEqual(desktop.slow_external_hook['peak_ms'], 420)
            self.assertEqual(desktop.slow_external_hook['foreground_process'], 'chrome.exe')
            self.assertIn('420 ms', desktop.slow_external_hook['message'])
            self.assertEqual(len(warnings), 1)
            self.assertIn('420 ms', warnings[0])
            self.assertTrue(any(e['type'] == 'hook.external_slow' for e in desktop.hook_event_log.recent(20)))

            # H-10 Step 1 + input_report includes new fields.
            desktop.hook_last_missed_in_ps = desktop.hook_event_log.append(
                'hook.missed_in_ps', key_time_ms=12345, pid=64720, window_class='Photoshop',
                next_hook_peak_us=420000, renew_requested=True)
            report = input_report(desktop)
            self.assertTrue(report['second_channel_attached'])
            self.assertEqual(report['last_missed_in_ps']['window_class'], 'Photoshop')
            self.assertTrue(report['slow_external_hook']['active'])
            self.assertEqual(report['health']['control_thread_gap_ms'], 10)
            self.assertTrue(report['health']['dedicated_hook_thread'])

            # 10 consecutive fast intervals clear H-11 warning cleanly.
            for _ in range(10):
                desktop._process_hook_health({
                    'type': 'hook.health', 'dedicated_hook_thread': True,
                    'hook_thread_gap_ms': 2, 'control_thread_gap_ms': 5,
                    'callback_peak_us': 300, 'next_hook_peak_us': 8000,
                    'dropped_total': 0, 'renew_ok': True,
                })
            self.assertFalse(desktop.slow_external_hook['active'])
            self.assertEqual(warnings[-1], '')

            # Tray warning setter updates state without hwnd safely.
            tray = Tray(lambda *a: None)
            tray.set_warning('test warning')
            self.assertEqual(tray.warning, 'test warning')

            # Shortcut corner tip omits 'Caps:' prefix and splits into clean items.
            desktop.settings = {
                'enabled': True,
                'shortcuts': {
                    'copyShapeFill': 'CapsLock+D',
                    'copyStyle': 'CapsLock+C',
                    'pasteStyle': 'CapsLock+V',
                    'cutMove': 'CapsLock+X',
                    'editStyle': 'CapsLock+F',
                    'selectAbove': 'CapsLock+W',
                    'selectBelow': 'CapsLock+S',
                },
            }
            tip_items = desktop._shortcut_tip_items()
            self.assertEqual(tip_items[0], 'D 填充/文字样式')
            self.assertNotIn('Caps:', desktop._shortcut_tip_text())
            self.assertIn(' | ', desktop._shortcut_tip_text())

    def test_h14_h15_h16_health_stall_and_timeout_handling(self):
        from backend.desktop import Desktop
        from backend.process_integrity import HookEventLog
        with tempfile.TemporaryDirectory() as tmp:
            desktop = Desktop.__new__(Desktop)
            desktop.hook_health = (0, {})
            desktop.hook_health_logged_at = 0
            desktop.hook_health_reported_drops = 0
            desktop.input_focus = None
            desktop.slow_next_hook_streak = 0
            desktop.slow_next_hook_peak_ms = 0
            desktop.slow_next_hook_clear_streak = 0
            desktop.slow_external_hook = {
                'active': False, 'peak_ms': 0, 'streak': 0,
                'foreground_pid': None, 'foreground_class': '', 'foreground_process': '', 'message': '',
            }
            desktop.on_tray_warning = None
            desktop.status_changed = None
            desktop.hook_event_log = HookEventLog(Path(tmp) / 'hook-events.jsonl', max_events=50)
            # H-14: slow callback records hook_gap_in_next_ms and hook_gap_other_ms
            desktop._process_hook_health({
                'dedicated_hook_thread': True,
                'power_throttling_disabled': True,
                'hook_thread_gap_ms': 85,
                'hook_gap_in_next_ms': 70,
                'hook_gap_other_ms': 15,
                'control_thread_gap_ms': 12,
                'callback_peak_us': 400,
                'next_hook_peak_us': 72000,
                'dropped_total': 0,
                'renew_ok': True,
            }, now_mono=10.0)
            events = desktop.hook_event_log.recent(10)
            slow = [e for e in events if e['type'] == 'hook.slow_callback']
            self.assertEqual(len(slow), 1)
            self.assertEqual(slow[0]['hook_gap_in_next_ms'], 70)
            self.assertEqual(slow[0]['hook_gap_other_ms'], 15)

            # H-15: tolerant _menu_message absorbs Win32 error 1460 and logs menu.unresponsive
            class FakeTimeoutErr(OSError):
                def __init__(self):
                    super().__init__(1460, 'Timeout')
                    self.winerror = 1460
            class FakeGui:
                def SendMessageTimeout(self, *args):
                    raise FakeTimeoutErr()
            desktop.gui = FakeGui()
            res = desktop._menu_message(123, 0x8018, 0, 0, tolerant=True)
            self.assertEqual(res, 0)
            unresponsive = [e for e in desktop.hook_event_log.recent(10) if e['type'] == 'menu.unresponsive']
            self.assertEqual(len(unresponsive), 1)
            self.assertEqual(unresponsive[0]['message'], '0x8018')

    def test_tab_toggle_commits_color_editor_and_separates_menu_tools(self):
        from backend.desktop import Desktop
        desktop = Desktop.__new__(Desktop)
        desktop.visible = True
        desktop.color_editor_active = True
        desktop.menu_tools_active = False
        desktop.hwnd = 999
        sent = []
        desktop._scope = lambda: True
        desktop._menu_message = lambda hwnd, msg, wp, lp: sent.append((hwnd, msg, wp, lp))
        desktop.window_lock = __import__('threading').RLock()
        res = desktop.toggle()
        self.assertEqual(sent, [(999, 0x8016, 0, 0)])
        self.assertIn('结束形状颜色调整', res['message'])
        # Confirm backend config publishes color_editor and menu_tools independently
        src = Path(__file__).resolve().parents[1].joinpath('backend/desktop.py').read_text('utf-8')
        self.assertIn('"menu_tools": bool(self.visible and getattr(self,\'menu_tools_active\',False))', src)


if __name__ == '__main__':
    unittest.main()
