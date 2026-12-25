import asyncio
import io
import json
import os
from pathlib import Path
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import AsyncMock, Mock

from backend.manager_protocol import MAX_PACKAGE, SHORTCUTS, ManagerProtocol
from backend.settings import DEFAULTS, validate


class CapturePipe(io.BytesIO):
    def close(self):
        if not self.closed:
            self.body = self.getvalue()
        super().close()


class ManagerProtocolTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.app = SimpleNamespace(
            dispatch=AsyncMock(return_value={'status': 'ok'}),
            preferences=SimpleNamespace(get=Mock(return_value={**DEFAULTS, 'menu_width': 460})),
            uxp=SimpleNamespace(prepare=Mock(return_value={'token': 'original-uxp-preview'}), export=Mock(return_value=b'ZIP')),
            plugins=SimpleNamespace(prepare=Mock(return_value={'token': 'original-script-preview'})),
        )
        self.protocol = ManagerProtocol(self.app)

    async def test_settings_patch_keeps_effective_unedited_settings_and_shortcuts(self):
        await self.protocol.request('settings.patch', {'settings': {'shortcuts.cutMove': 'ctrl+capslock+x', 'ime_hook': False}})
        action, args = self.app.dispatch.await_args.args
        self.assertEqual(action, 'settings.save')
        settings = args['settings']
        self.assertEqual(settings['menu_width'], 460)
        self.assertEqual(settings['shortcuts']['cutMove'], 'ctrl+capslock+x')
        self.assertEqual(settings['shortcuts']['toggle'], DEFAULTS['shortcuts']['toggle'])
        self.assertEqual(DEFAULTS['shortcuts']['cutMove'], 'capslock+x')
        self.assertIs(settings['ime_hook'], False)

    async def test_shortcut_feedback_uses_save_rules_for_both_conflicting_rows(self):
        stock = {key: DEFAULTS['shortcuts'][key] for key in SHORTCUTS}
        shortcuts = dict(stock, toggle='', hide='ctrl+', select=' Ctrl+Shift+F7 ',
                         color='shift+ctrl+f7', moveToTop='q')
        reply = await self.protocol.request('settings.shortcuts.validate', {'shortcuts': shortcuts})
        self.assertEqual(reply, {'issues': {'toggle': 'required', 'hide': 'incomplete', 'select': 'conflict',
                                           'color': 'conflict', 'moveToTop': 'invalid'}})
        self.app.preferences.get.assert_not_called()
        self.app.dispatch.assert_not_awaited()
        with self.assertRaises(ValueError):
            validate({**DEFAULTS, 'shortcuts': {**DEFAULTS['shortcuts'], **shortcuts}})
        shortcuts.update(toggle=stock['toggle'], hide=stock['hide'], color='', moveToTop='f8', editStyle='f')
        reply = await self.protocol.request('settings.shortcuts.validate', {'shortcuts': shortcuts})
        self.assertEqual(reply, {'issues': {}})
        effective = validate({**DEFAULTS, 'shortcuts': {**DEFAULTS['shortcuts'], **shortcuts}})
        self.assertEqual(effective['shortcuts']['select'], 'ctrl+shift+f7')

    async def test_shortcut_feedback_rejects_obsolete_and_incomplete_payloads(self):
        shortcuts = {key: DEFAULTS['shortcuts'][key] for key in SHORTCUTS}
        invalid = (
            {},
            {'shortcuts': dict(shortcuts, moveUp='f6')},
            {'shortcuts': {key: value for key, value in shortcuts.items() if key != 'hide'}},
            {'shortcuts': dict(shortcuts, hide=27)},
            {'shortcuts': shortcuts, 'path': 'unsafe.json'},
        )
        for payload in invalid:
            with self.subTest(payload=payload), self.assertRaises(ValueError):
                await self.protocol.request('settings.shortcuts.validate', payload)
        self.app.dispatch.assert_not_awaited()

    async def test_no_document_dispatch_or_obsolete_shortcut_write(self):
        for action, args in [('layer.action', {}), ('settings.patch', {'settings': {'shortcuts.moveUp': 'f6'}}),
                             ('settings.patch', {'settings': {'menu_height': True}})]:
            with self.assertRaises(ValueError):
                await self.protocol.request(action, args)
        self.app.dispatch.assert_not_awaited()

    async def test_direct_file_actions_cannot_start_during_service_shutdown(self):
        self.app.closing = True
        with self.assertRaises(RuntimeError):
            await self.protocol.request('package.export', {'kind': 'uxp', 'path': 'not-selected.zip'})
        self.app.uxp.export.assert_not_called()

    async def test_preview_and_export_reuse_selected_package_kind(self):
        with tempfile.TemporaryDirectory() as root:
            package = Path(root) / 'selected.zip'
            package.write_bytes(b'EXISTING')
            response = await self.protocol.request('package.preview', {'kind': 'plugins', 'path': str(package)})
            self.assertEqual(response, {'token': 'original-script-preview'})
            self.app.plugins.prepare.assert_called_once_with(b'EXISTING')
            self.app.uxp.prepare.assert_not_called()
            await self.protocol.request('package.export', {'kind': 'uxp', 'path': str(package)})
            self.assertEqual(package.read_bytes(), b'ZIP')

    async def test_preview_rejects_incorrect_paths_and_oversized_input(self):
        with tempfile.TemporaryDirectory() as root:
            package = Path(root) / 'oversize.zip'
            with package.open('wb') as stream:
                stream.truncate(MAX_PACKAGE + 1)
            for filename in ('relative.zip', str(package.with_suffix('.txt')), str(package)):
                with self.assertRaises(ValueError):
                    await self.protocol.request('package.preview', {'kind': 'uxp', 'path': filename})
            self.app.uxp.prepare.assert_not_called()

    async def test_export_cannot_replace_a_changed_destination(self):
        with tempfile.TemporaryDirectory() as root:
            report = Path(root) / 'report.json'
            report.write_text('first', 'utf-8')

            async def collect(_action, _args):
                report.write_text('new concurrently saved content', 'utf-8')
                return {'status': 'ok'}

            self.app.dispatch.side_effect = collect
            with self.assertRaisesRegex(ValueError, '导出目标已变化'):
                await self.protocol.request('report.export', {'report': 'tasks.list', 'path': str(report)})
            self.assertEqual(report.read_text('utf-8'), 'new concurrently saved content')
            self.assertEqual(list(Path(root).iterdir()), [report])

    async def test_pipe_only_issues_each_numbered_request_once_and_replies_with_service_pid(self):
        commands = [dict(id=1, action='uxp.enable', args={}), dict(id=1, action='uxp.enable', args={}),
                    dict(id=2, action='status', args={})]
        stdin = CapturePipe()
        stdout = io.BytesIO(b''.join(json.dumps(command).encode() + b'\n' for command in commands))
        process = SimpleNamespace(stdout=stdout, stdin=stdin)
        await asyncio.to_thread(self.protocol.serve, process, asyncio.get_running_loop(), threading.Event())
        self.assertEqual([call.args[0] for call in self.app.dispatch.await_args_list], ['uxp.enable', 'status'])
        replies = [json.loads(line) for line in stdin.body.splitlines()]
        self.assertEqual([(row['id'], row['pid'], row['ok']) for row in replies],
                         [(1, os.getpid(), True), (1, os.getpid(), False), (2, os.getpid(), True)])

    async def test_backtick_shortcut_is_accepted_as_single_and_combo_key(self):
        from backend.settings import chord, shortcut_issues
        self.assertEqual(chord('`'), (192,))
        self.assertEqual(chord('ctrl+`'), (17, 192))
        self.assertEqual(chord('capslock+`'), (20, 192))
        shortcuts = {**DEFAULTS['shortcuts'], 'toggle': '`'}
        self.assertEqual(shortcut_issues(shortcuts), {})
        validated = validate({**DEFAULTS, 'shortcuts': shortcuts})
        self.assertEqual(validated['shortcuts']['toggle'], '`')
        protocol_shortcuts = {k: v for k, v in shortcuts.items() if k not in ('moveUp', 'moveDown')}
        reply = await self.protocol.request('settings.shortcuts.validate', {'shortcuts': protocol_shortcuts})
        self.assertEqual(reply, {'issues': {}})

    async def test_auto_restore_tab_chrome_setting_and_manual_action(self):
        legacy = {k: v for k, v in DEFAULTS.items() if k != 'auto_restore_tab_chrome'}
        self.assertTrue(validate(legacy)['auto_restore_tab_chrome'])
        self.assertFalse(validate({**legacy, 'auto_restore_tab_chrome': False})['auto_restore_tab_chrome'])
        await self.protocol.request('settings.patch', {'settings': {'auto_restore_tab_chrome': False}})
        self.assertEqual(self.app.dispatch.await_args.args[0], 'settings.save')
        self.assertFalse(self.app.dispatch.await_args.args[1]['settings']['auto_restore_tab_chrome'])
        await self.protocol.request('ui.restore_tab_chrome', {})
        self.assertEqual(self.app.dispatch.await_args.args[0], 'ui.restore_tab_chrome')
