import runpy
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch
from backend.paths import ROOT, resource_root, runtime_dir, overlay_command, hotkey_host_command, menu_host_command
from backend.uxp_files import FILES, MODULES, source_files
from tools.frontend_build import check


class PackagingTests(unittest.TestCase):
    def test_uxp_resources_are_whitelisted_without_credentials(self):
        spec=(ROOT/'151500px-menu.spec').read_text('utf-8')
        for name in ('manifest.json','main.js','labels.js'):
            self.assertIn('uxp/offline-probe/'+name,spec)
        self.assertIn('for name in MODULES',spec)
        self.assertEqual(source_files(ROOT/'uxp/offline-probe'),FILES)
        self.assertEqual(set(MODULES),{str(path.relative_to(ROOT/'uxp/offline-probe')).replace('\\','/')
                                      for path in (ROOT/'uxp/offline-probe/src').glob('*.js')})
        self.assertNotIn('probe-config.js',spec)
        self.assertNotIn('uxp-config.json',spec)

    def test_only_current_process_local_ime_is_built_and_packaged(self):
        spec=(ROOT/'151500px-menu.spec').read_text('utf-8').lower()
        build=(ROOT/'build-exe.ps1').read_text('utf-8').lower()
        self.assertIn('native/inputcontext.dll',spec)
        self.assertIn('build-input-context.ps1',build)
        self.assertNotIn('inputservice.dll',spec)
        self.assertNotIn('build-input-service.ps1',build)

    def test_wave_two_artifacts_include_native_runtime_dependencies_without_legacy_web_bundle(self):
        spec=(ROOT/'151500px-menu.spec').read_text('utf-8')
        build=(ROOT/'build-exe.ps1').read_text('utf-8')
        package=(ROOT/'tools/build-backend-package.py').read_text('utf-8')
        for component in ('native/MenuHost.dll','native/HotkeyHost.dll','native/InputContext.dll','native/control/ControlHost.exe'):
            self.assertIn(component,spec)
            self.assertIn(component,package)
        self.assertIn('build-unified-exe.py',build)
        self.assertNotIn('GlyphOutlineHost.exe',spec)
        self.assertNotIn('frontend/dist',spec)
        self.assertIn('backend.text_object_render',spec)
        for helper in ('build-control-host.ps1','build-menu-host.ps1','build-hotkey-host.ps1','build-input-context.ps1'):
            self.assertIn(helper,build)
        self.assertNotIn('build-glyph-outlines.ps1',build)

    def test_spec_keeps_native_icons_and_packaging_gate_without_frontend_dist(self):
        data = {}
        installer = SimpleNamespace(GetModule=Mock())
        analysis = Mock(return_value=SimpleNamespace(pure=[], scripts=[], binaries=[], datas=[]))
        exe = Mock()
        with patch.object(sys, 'argv', ['151500px-menu.spec']), \
             patch.object(sys, 'path', sys.path.copy()), \
             patch.dict(sys.modules, {'comtypes.client': installer}), \
             patch('subprocess.run') as gate:
            runpy.run_path(str(ROOT/'151500px-menu.spec'), init_globals={
                'SPECPATH': str(ROOT), 'Analysis': analysis, 'PYZ': Mock(), 'EXE': exe, 'COLLECT': Mock(),
            })
            data.update(analysis.call_args.kwargs)
            self.assertIn('test_menu_ui_contract.py', gate.call_args.args[0])
            bundled = dict(data['datas'])
        self.assertNotIn('frontend/dist', bundled.values())
        for name in ('icon.ico', 'tray.ico', 'tray-update.ico'):
            source = ROOT/'native/assets'/name
            self.assertEqual(bundled[str(source)], 'frontend/public')
            self.assertEqual(source.read_bytes(), (ROOT/'frontend/public'/name).read_bytes())
        self.assertEqual(exe.call_args.kwargs['icon'], str(ROOT/'native/assets/icon.ico'))

    def test_prebuilt_frontend_rejects_incomplete_or_unbuilt_inputs(self):
        with tempfile.TemporaryDirectory() as folder:
            bundle = Path(folder)
            entry = bundle / 'index.html'
            with self.assertRaisesRegex(ValueError, 'Missing index.html'):
                check(bundle)
            for script, error in [('https://example.invalid/remote.js', 'Invalid bundled'),
                                  ('/%2e%2e/outside.js', 'Invalid bundled'),
                                  ('/assets/missing.js', 'Missing or empty'),
                                  ('/src/index.jsx', 'not built JavaScript')]:
                (bundle / 'src').mkdir(exist_ok=True)
                (bundle / 'src/index.jsx').write_text('source', encoding='utf-8')
                entry.write_text(f'<script type="module" src="{script}"></script>', encoding='utf-8')
                with self.subTest(script=script), self.assertRaisesRegex(ValueError, error):
                    check(bundle)


    def test_installed_entry_uses_its_own_data_root(self):
        with tempfile.TemporaryDirectory() as folder:
            installed=Path(folder)/'redirected/PhotoshopMenu/app/151500px-menu.exe'
            with patch.object(sys,'frozen',True,create=True),patch.object(sys,'executable',str(installed)),patch.dict('os.environ',{'LOCALAPPDATA':str(Path(folder)/'different-user-location')}):
                self.assertEqual(runtime_dir(),installed.resolve().parent.parent)
    def test_development_resources_and_data_are_in_project(self):
        with patch.object(sys, 'frozen', False, create=True):
            self.assertEqual(resource_root(), ROOT)
            self.assertEqual(runtime_dir(), ROOT / '.runtime')
            args = overlay_command('http://localhost:15151', 'secret', ROOT / '.runtime')
            self.assertEqual(args[0], str(ROOT/'native/MenuHost.exe'))
            self.assertIn('--parent',args)

    def test_frozen_resources_are_separate_from_persistent_data(self):
        with tempfile.TemporaryDirectory() as folder:
            with patch.object(sys, 'frozen', True, create=True), \
                 patch.object(sys, '_MEIPASS', str(Path(folder)/'extracted'), create=True), \
                 patch.dict('os.environ', {'LOCALAPPDATA': str(Path(folder)/'user')}):
                self.assertEqual(resource_root(), Path(folder)/'extracted')
                self.assertEqual(runtime_dir(), Path(folder)/'user'/'151500px-menu')
                args = overlay_command('http://localhost:15151', 'secret', runtime_dir())
                self.assertEqual(args[0], str(Path(folder)/'extracted/native/MenuHost.exe'))
                self.assertNotIn('-m', args)
                self.assertEqual(args[-2:], ['--icon', str(Path(folder)/'extracted/frontend/public/icon.ico')])

    def test_unified_frozen_host_dispatches_via_main_exe(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            exe = root / '151500px-menu.exe'
            exe.write_bytes(b'stub')
            native = root / '_internal/native'
            native.mkdir(parents=True)
            (native / 'HotkeyHost.dll').write_bytes(b'dll')
            (native / 'MenuHost.dll').write_bytes(b'dll')
            with patch.object(sys, 'frozen', True, create=True), \
                 patch.object(sys, '_MEIPASS', str(root / '_internal'), create=True), \
                 patch.object(sys, 'executable', str(exe)):
                self.assertEqual(hotkey_host_command('--parent', '123'), [str(exe.resolve()), '--hotkey-host', '--parent', '123'])
                self.assertEqual(menu_host_command('--self-test'), [str(exe.resolve()), '--menu-host', '--self-test'])
                overlay = overlay_command('http://localhost:15151', 'secret', root / 'runtime')
                self.assertEqual(overlay[:2], [str(exe.resolve()), '--menu-host'])
                self.assertIn('--parent', overlay)


if __name__ == '__main__':
    unittest.main()
