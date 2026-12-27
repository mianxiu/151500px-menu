import asyncio
import json
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock

from backend.paths import ROOT
from backend.uxp_management import validate
from backend.uxp_bridge import UxpTransport
from backend.uxp_wake import UxpWake, UxpWakeHandler


class WakeTests(unittest.IsolatedAsyncioTestCase):
    def test_permissions_are_limited_to_local_wake_endpoint(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp) / 'plugin'
            shutil.copytree(ROOT / 'uxp/offline-probe', folder)
            manifest = validate(folder)
            permissions = manifest['requiredPermissions']
            self.assertEqual(permissions['network'], {'domains': ['ws://localhost:15151']})
            for domains in ('all', ['ws://localhost'], ['ws://localhost:15151', 'https://example.org']):
                permissions['network']['domains'] = domains
                (folder / 'manifest.json').write_text(json.dumps(manifest), encoding='utf-8')
                with self.assertRaises(ValueError):
                    validate(folder)
            del permissions['network']
            (folder / 'manifest.json').write_text(json.dumps(manifest), encoding='utf-8')
            validate(folder)

    async def test_only_selected_socket_gets_a_constant_notice(self):
        wake = UxpWake()
        selected, other = Mock(), Mock()
        key = wake.attach(selected)
        self.assertRegex(key, r'^[0-9a-f]{32}$')
        self.assertNotEqual(key, wake.attach(other))
        for channel, signal in ((None, '!'), (key, 'command'), (key, '!'), (key, '?')):
            await asyncio.to_thread(wake.notify, channel, signal)
        await asyncio.sleep(0)
        wake.detach(key)
        wake.notify(key, '!')
        await asyncio.sleep(0)
        self.assertEqual([c.args for c in selected.ring.call_args_list], [('!',), ('?',)])
        other.ring.assert_not_called()
        self.assertFalse(UxpWakeHandler.check_origin(None, 'https://example.org'))
        self.assertFalse(UxpWakeHandler.check_origin(None, 'http://127.0.0.1:15151'))

    def test_sdk_signal_validates_window_and_only_posts_constant_hints(self):
        import os
        from unittest.mock import patch
        from backend.uxp_bridge import notify_sdk
        hello = dict(photoshop_version='24.0.1', sdk_wake=173)
        with patch.dict(os.environ, PX_MENU_DISABLE_SDK_WAKE='0'), \
             patch('backend.uxp_bridge.photoshop_identity', return_value=(7, 122)) as identity, \
             patch('win32gui.FindWindowEx', return_value=41), \
             patch('win32gui.GetClassName', return_value='151500px.SDK.Wake.v1') as name, \
             patch('win32process.GetWindowThreadProcessId', return_value=(1, 7)), \
             patch('win32gui.PostMessage') as post:
            self.assertFalse(notify_sdk(hello, 'invalid'))
            for value in ([], True, 0, -1, 2**31, [41, 3]):
                self.assertFalse(notify_sdk(dict(hello, sdk_wake=value), '!'))
            self.assertFalse(notify_sdk(dict(hello, photoshop_version='26.0.0'), '!'))
            post.assert_not_called()
            self.assertTrue(notify_sdk(hello, '!'))
            self.assertTrue(notify_sdk(hello, '?'))
            self.assertEqual([c.args for c in post.call_args_list],
                             [(41, 0x8541, 1, 173), (41, 0x8541, 2, 173)])
            identity.return_value = None
            self.assertFalse(notify_sdk(hello, '!'))
            name.return_value = 'other'
            self.assertFalse(notify_sdk(hello, '!'))
            self.assertEqual(post.call_count, 2)

    def test_sdk_disable_switch_keeps_the_file_path(self):
        import os
        from unittest.mock import patch
        from backend.uxp_bridge import notify_sdk
        with patch.dict(os.environ, PX_MENU_DISABLE_SDK_WAKE='1'), \
             patch('win32gui.FindWindowEx') as find:
            self.assertFalse(notify_sdk(dict(photoshop_version='24.0.1', sdk_wake=173), '!'))
            find.assert_not_called()

    def test_committed_command_uses_only_one_live_channel(self):
        from unittest.mock import patch
        transport = object.__new__(UxpTransport)
        transport.wake_plugin = Mock()
        hello = dict(photoshop_version='24.0.1', sdk_wake=173)
        with patch('backend.uxp_bridge.notify_sdk', return_value=True) as sdk:
            transport.notify_plugin(hello, '!')
            sdk.assert_called_once_with(hello, '!')
            transport.wake_plugin.assert_not_called()
            sdk.reset_mock()
            transport.notify_plugin(dict(hello, wake_channel='a'*32), '?')
            sdk.assert_not_called()
            transport.wake_plugin.assert_called_once_with('a'*32, '?')
            sdk.side_effect = OSError('window closed')
            transport.notify_plugin(hello, '!')
            sdk.assert_called_once_with(hello, '!')
            transport.wake_plugin.assert_called_once_with('a'*32, '?')

    async def test_disconnected_notice_cannot_fail_a_committed_write(self):
        transport = object.__new__(UxpTransport)
        transport.wake_plugin = Mock(side_effect=RuntimeError('closed'))
        transport.notify_plugin({'wake_channel': 'a' * 32}, '!')
        transport.wake_plugin.assert_called_once_with('a' * 32, '!')
