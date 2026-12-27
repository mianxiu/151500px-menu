import tempfile
import unittest
from pathlib import Path

from backend.settings import Settings, PREFIX_KEYS, validate


class ShortcutRoleTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name) / 'settings.json'
        self.settings = Settings(self.path)

    def test_migrate_reload_swap_and_preserve_edits(self):
        data = self.settings.get()
        self.assertEqual((data['shortcuts']['toggle'], data['shortcut_prefix']), ('tab', 'capslock'))
        for role in PREFIX_KEYS:
            if role in ('f2', 'f5'):
                continue  # reserved by existing layer operations
            data.update(shortcut_prefix=role)
            data['shortcuts'].update(toggle='capslock' if role=='tab' else 'tab',
                                     color='ctrl+alt+7', pasteStyle='')
            saved = self.settings.save(data)
            self.assertEqual(Settings(self.path).get(), saved)
            self.assertEqual(saved['shortcuts']['extendAbove'], 'shift+'+role+'+w')
            self.assertEqual(saved['shortcuts']['copyStyle'], role+'+c')
            self.assertEqual(saved['shortcuts']['pasteStyle'], '')
            self.assertEqual(saved['shortcuts']['color'], 'ctrl+alt+7')
            data = saved

    def test_conflicts_never_publish_and_bad_prefix_rejected(self):
        for role in ('tab','f2','f5','ctrl','x','unknown'):
            with self.assertRaises(ValueError):
                self.settings.save(dict(self.settings.get(), shortcut_prefix=role))
            self.assertFalse(self.path.exists())
        invalid = self.settings.get()
        invalid['shortcuts']['color'] = 'f11+c'
        with self.assertRaises(ValueError):
            validate(invalid)

    def test_conflicts_leave_current_bindings_untouched(self):
        original = self.settings.get()
        for key in ('capslock+g', 'capslock', 'ctrl+esc', 'alt+tab', 'alt+f4',
                    'ctrl+alt+capslock+g', 'q', 'shift+ctrl+esc', 'ctrl+f',
                    'shift+f', 'shift+ctrl+f', 'ctrl+shift+f'):
            data = self.settings.get()
            data['shortcuts']['color'] = key
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.settings.save(data)
            self.assertEqual(self.settings.get(), original)
            self.assertFalse(self.path.exists())

    def test_legacy_data_gets_default_and_self_edits_round_trip(self):
        data = self.settings.get()
        del data['shortcut_prefix']
        self.assertEqual(validate(data)['shortcut_prefix'], 'capslock')
        data['shortcuts'].update(copyStyle='', color='capslock+c')
        saved = self.settings.save(data)
        self.assertEqual(Settings(self.path).get(), saved)


class ShortcutFileTests(unittest.IsolatedAsyncioTestCase):
    async def test_export_import_retains_role_and_legacy_full_import(self):
        import json
        from types import SimpleNamespace
        from backend.manager_protocol import ManagerProtocol

        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'keys.json'
            settings = Settings(Path(temp) / 'settings.json')
            legacy = settings.get()
            edit = settings.get()
            edit.update(shortcut_prefix='f9')
            edit['shortcuts']['toggle'] = 'f8'
            custom = settings.save(edit)

            async def dispatch(action, args):
                self.assertEqual(action, 'settings.save')
                return settings.save(args['settings'])

            protocol = ManagerProtocol(SimpleNamespace(preferences=settings, dispatch=dispatch))
            await protocol.request('settings.shortcuts.export', {'path': str(path)})
            settings.save(legacy)
            await protocol.request('settings.shortcuts.import', {'path': str(path)})
            self.assertEqual(settings.get(), custom)
            path.write_text(json.dumps({'format':'151500px-menu-shortcuts', 'version':1,
                                        'shortcuts':legacy['shortcuts']}), 'utf8')
            await protocol.request('settings.shortcuts.import', {'path': str(path)})
            self.assertEqual(settings.get(), legacy)
            settings.save(custom)
            old = dict(legacy['shortcuts'], color='capslock+g')
            del old['collapseGroups']
            path.write_text(json.dumps({'shortcuts':old}), 'utf8')
            await protocol.request('settings.shortcuts.import', {'path': str(path)})
            self.assertEqual(settings.get()['shortcut_prefix'], 'capslock')
            self.assertEqual(settings.get()['shortcuts']['color'], 'capslock+g')
            self.assertEqual(settings.get()['shortcuts']['collapseGroups'], '')
