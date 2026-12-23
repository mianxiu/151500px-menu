# Build a fast-start directory distribution (onedir, zero %TEMP% extraction),
# including its native-menu worker mode.
import argparse
from pathlib import Path
import subprocess
import sys
from comtypes.client import GetModule

root = Path(SPECPATH)
parser = argparse.ArgumentParser(description='151500px-menu frozen resource options')
parser.add_argument('--frontend-fallback', type=Path)
fallback = parser.parse_args().frontend_fallback
sys.path.insert(0, str(root))
from backend.uxp_files import MODULES
from tools.frontend_build import check
frontend_dist = check(fallback) if fallback else root / 'frontend/dist'
native_assets = root / 'native/assets'
GetModule('UIAutomationCore.dll')
subprocess.run([sys.executable, '-m', 'unittest', 'discover', '-s', str(root/'tests'),
                '-p', 'test_menu_ui_contract.py'], cwd=root, check=True)
a = Analysis(
    [str(root / 'main.py')], pathex=[str(root)], binaries=[],
    datas=[(str(root / 'tools/inspect-panels.ps1'), 'tools'),(str(root / 'tools/inspect-uxp.ps1'), 'tools'),(str(frontend_dist), 'frontend/dist'),
                      (str(native_assets / 'icon.ico'), 'frontend/public'),
                      (str(native_assets / 'tray.ico'), 'frontend/public'),
                      (str(native_assets / 'tray-update.ico'), 'frontend/public'),
                      (str(root / 'native/HotkeyHost.exe'), 'native'),
                      (str(root / 'native/MenuHost.exe'), 'native'),
                      (str(root / 'native/GlyphOutlineHost.exe'), 'native'),
                      (str(root / 'native/InputContext.dll'), 'native'),
                      (str(root / 'native/control/ControlHost.exe'), 'native/control'),
                      (str(root / 'native/fonts'), 'native/fonts'),
                      (str(root / 'native/vendor/imgui/LICENSE.txt'), 'native/licenses/imgui'),
                      (str(root / 'native/vendor/json/LICENSE.MIT'), 'native/licenses/json'),
                      (str(root / 'native/vendor/manifest.json'), 'native/licenses'),
                      (str(root / 'uxp/offline-probe/manifest.json'), 'uxp/offline-probe'),
                      (str(root / 'generator/text-canvas'), 'generator/text-canvas'),
                      (str(root / 'tools/photoshop-filter-probe/bin'), 'tools/photoshop-filter-probe/bin'),
                      (str(root / 'tools/photoshop-filter-probe/uxp'), 'tools/photoshop-filter-probe/uxp'),
                      (str(root / 'uxp/offline-probe/main.js'), 'uxp/offline-probe'),
                      (str(root / 'uxp/offline-probe/labels.js'), 'uxp/offline-probe'),
                      (str(root / 'jsx'), 'jsx')]+[
                      (str(root / 'uxp/offline-probe' / name), 'uxp/offline-probe/src') for name in MODULES],
    # Retain the historical renderer until both old PSDs pass Photoshop migration acceptance.
    hiddenimports=['win32timezone', 'backend.overlay', 'backend.text_object_render', 'comtypes.gen.UIAutomationClient'],
    hookspath=[], runtime_hooks=[], excludes=[
        'tkinter', 'matplotlib', 'dearpygui',
        'win32ui', 'pywin', 'pywin.dialogs', 'pywin.framework', 'Pythonwin',
        'unittest', 'pydoc', 'pydoc_data', 'doctest',
    ], noarchive=False,
)
pyz = PYZ(a.pure)
exe = EXE(pyz, a.scripts, [], exclude_binaries=True, name='151500px-menu',
          debug=False, bootloader_ignore_signals=False, strip=False, upx=False,
          console=False, disable_windowed_traceback=False,
          icon=str(native_assets / 'icon.ico'),
          version=str(root / 'tools/windows-version.txt'),
          uac_admin=False)
coll = COLLECT(exe, a.binaries, a.datas, strip=False, upx=False, name='151500px-menu')
