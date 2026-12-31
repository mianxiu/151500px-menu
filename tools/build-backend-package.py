"""Distribute the directory-mode (onedir) or onefile backend with UXP resources."""
import hashlib
import argparse
from pathlib import Path
import sys
import zipfile
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from backend.version import APP_VERSION
from backend.uxp_management import UxpManager
from backend.uxp_files import FILES
from backend.filter_install import NATIVE, RECEIVER, REVISIONS, digest
from PyInstaller.archive.readers import CArchiveReader
import win32api

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--exe',type=Path,default=ROOT/'dist/151500px-menu/151500px-menu.exe')
parser.add_argument('--output-dir',type=Path,default=ROOT/'dist')
args=parser.parse_args()
exe=args.exe.resolve()
output_dir=args.output_dir.resolve()
output_dir.mkdir(parents=True,exist_ok=True)
assert exe.name=='151500px-menu.exe', 'The unified package must contain 151500px-menu.exe'
parts=[int(p) for p in APP_VERSION.split('.')]
info=win32api.GetFileVersionInfo(str(exe),'\\')
assert (info['FileVersionMS'],info['FileVersionLS'])==((parts[0]<<16)|parts[1],parts[2]<<16)
internal_dir = exe.parent / '_internal'
onedir = internal_dir.is_dir()
if onedir:
    all_files = {p.relative_to(internal_dir).as_posix(): p for p in internal_dir.rglob('*') if p.is_file()}
    resources = {n for n in all_files if n.startswith('uxp/offline-probe/')}
    assert resources == {'uxp/offline-probe/' + n for n in FILES}, resources
    for n in resources:
        assert all_files[n].read_bytes() == (ROOT / n).read_bytes(), n
    for folder, files in [('bin', NATIVE), ('uxp', RECEIVER)]:
        for filename in files:
            path = f'tools/photoshop-filter-probe/{folder}/{filename}'
            assert digest(filename, all_files[path].read_bytes()) == REVISIONS[filename][-1], path
    assert not any(Path(name).name.lower() == 'inputservice.dll' for name in all_files), 'Retired machine-wide TIP in package'
    for n in ('native/MenuHost.dll', 'native/HotkeyHost.dll', 'native/InputContext.dll', 'PYZ.pyz', 'pyi_boot.zip'):
        assert n in all_files and all_files[n].stat().st_size > 0, n
    for n in ('native/MenuHost.dll', 'native/HotkeyHost.dll', 'native/InputContext.dll'):
        assert all_files[n].read_bytes() == (ROOT / n).read_bytes(), n
    assert 'native/MenuHost.exe' not in all_files and 'native/HotkeyHost.exe' not in all_files
    assert 'native/GlyphOutlineHost.exe' not in all_files
    assert not any(name.startswith('frontend/dist/') for name in all_files)
    control = 'native/control/ControlHost.exe'
    assert all_files[control].read_bytes() == (ROOT / control).read_bytes(), control
    assert not any('webview2' in name.lower() for name in all_files)
else:
    archive=CArchiveReader(str(exe));names={n.replace(chr(92),'/'):n for n in archive.toc}
    resources={n for n in names if n.startswith('uxp/offline-probe/')}
    assert resources=={'uxp/offline-probe/'+n for n in FILES},resources
    for n in resources:assert archive.extract(names[n])==(ROOT/n).read_bytes()
    for folder, files in [('bin', NATIVE), ('uxp', RECEIVER)]:
        for filename in files:
            path = f'tools/photoshop-filter-probe/{folder}/{filename}'
            assert digest(filename, archive.extract(names[path])) == REVISIONS[filename][-1], path
    assert not any(Path(name).name.lower()=='inputservice.dll' for name in names), 'Retired machine-wide TIP in package'
    for n in ('native/MenuHost.exe','native/HotkeyHost.exe','native/InputContext.dll'):
        assert archive.extract(names[n])==(ROOT/n).read_bytes(),n
    control = 'native/control/ControlHost.exe'
    assert archive.extract(names[control]) == (ROOT/control).read_bytes(), control
    assert not any('webview2' in name.lower() for name in names)
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
exe_checksum=output_dir/'151500px-menu.exe.sha256'
exe_checksum.write_text(sha(exe)+'  151500px-menu.exe\n','ascii')
plugin=output_dir/('151500px-menu-UXP-'+APP_VERSION+'.zip')
plugin.write_bytes(UxpManager(ROOT/'.runtime',ROOT/'uxp/offline-probe',ROOT/'.runtime/unused-package-root').export_builtin())
output=output_dir/('151500px-menu-Backend-'+APP_VERSION+'.zip')
with zipfile.ZipFile(output,'w',zipfile.ZIP_DEFLATED,compresslevel=9) as bundle:
    if onedir:
        app_root = exe.parent
        for item in sorted(app_root.rglob('*')):
            if item.is_file():
                bundle.write(item, '151500px-menu/' + item.relative_to(app_root).as_posix())
        for p in (exe_checksum,ROOT/'OFFLINE-INSTALL.md',ROOT/'PERFORMANCE.md',ROOT/'RELEASES.md',ROOT/'LICENSE',ROOT/'THIRD_PARTY_NOTICES.md',plugin):bundle.write(p,p.name)
    else:
        for p in (exe,exe_checksum,ROOT/'OFFLINE-INSTALL.md',ROOT/'PERFORMANCE.md',ROOT/'RELEASES.md',ROOT/'LICENSE',ROOT/'THIRD_PARTY_NOTICES.md',plugin):bundle.write(p,p.name)
    bundle.write(ROOT/'docs/CONTEXT-COVERAGE.md','docs/CONTEXT-COVERAGE.md')
    bundle.write(ROOT/'docs/UPDATES.md','docs/UPDATES.md')
    bundle.write(ROOT/'docs/DIAGNOSTICS.md','docs/DIAGNOSTICS.md')
    bundle.write(ROOT/'docs/UXP-LOADING.md','docs/UXP-LOADING.md')
    bundle.write(ROOT/'docs/READ-STRATEGIES.md','docs/READ-STRATEGIES.md')
    bundle.write(ROOT/'docs/CREATION-TREES.md','docs/CREATION-TREES.md')
    bundle.write(ROOT/'docs/CAPS-EXECUTION.md','docs/CAPS-EXECUTION.md')
    bundle.write(ROOT/'docs/DIVERSE-LAYERS.md','docs/DIVERSE-LAYERS.md')
    bundle.write(ROOT/'docs/UI-GUIDE.md','docs/UI-GUIDE.md')
    bundle.write(ROOT/'docs/UI-TYPOGRAPHY.md','docs/UI-TYPOGRAPHY.md')
    bundle.write(ROOT/'docs/MENU-RECOVERY.md','docs/MENU-RECOVERY.md')
    bundle.write(ROOT/'docs/SHORTCUTS.md','docs/SHORTCUTS.md')
    bundle.write(ROOT/'docs/MASK-PREVIEW.md','docs/MASK-PREVIEW.md')
    bundle.write(ROOT/'docs/GRADIENT-EDITOR.md','docs/GRADIENT-EDITOR.md')
    bundle.write(ROOT/'docs/PREVIEW-PROGRESS.md','docs/PREVIEW-PROGRESS.md')
    bundle.write(ROOT/'docs/PREVIEW-EXECUTION.md','docs/PREVIEW-EXECUTION.md')
    bundle.write(ROOT/'docs/BATCH-MASKS.md','docs/BATCH-MASKS.md')
    bundle.write(ROOT/'docs/SHAPE-PAINT-CLIPBOARD.md','docs/SHAPE-PAINT-CLIPBOARD.md')
    bundle.write(ROOT/'docs/NATIVE-COLOR-CHANNELS.md','docs/NATIVE-COLOR-CHANNELS.md')
    bundle.write(ROOT/'docs/PERCEPTUAL-COLOR.md','docs/PERCEPTUAL-COLOR.md')
    bundle.write(ROOT/'docs/LEGACY-PREVIEW.md','docs/LEGACY-PREVIEW.md')
    bundle.write(ROOT/'docs/VERSION-HEALTH.md','docs/VERSION-HEALTH.md')
    bundle.write(ROOT/'docs/TEXT-TOOLS.md','docs/TEXT-TOOLS.md')
    bundle.write(ROOT/'docs/TEXT-LIST-OBJECTS.md','docs/TEXT-LIST-OBJECTS.md')
    bundle.write(ROOT/'docs/TEXT-VECTOR-OBJECTS.md','docs/TEXT-VECTOR-OBJECTS.md')
    bundle.write(ROOT/'docs/TEXT-STYLE-PLAN.md','docs/TEXT-STYLE-PLAN.md')
    bundle.write(ROOT/'docs/TEXT-PREVIEW-PERFORMANCE.md','docs/TEXT-PREVIEW-PERFORMANCE.md')
    bundle.write(ROOT/'docs/INDIVIDUAL-SMART-OBJECTS.md','docs/INDIVIDUAL-SMART-OBJECTS.md')
    bundle.write(ROOT/'docs/LAYER-SORTING.md','docs/LAYER-SORTING.md')
    bundle.write(ROOT/'docs/LAYER-FOCUS.md','docs/LAYER-FOCUS.md')
    bundle.write(ROOT/'docs/INPUT-LANGUAGE-ASSESSMENT.md','docs/INPUT-LANGUAGE-ASSESSMENT.md')
    bundle.write(ROOT/'docs/HOOK-COMPATIBILITY.md','docs/HOOK-COMPATIBILITY.md')
    bundle.write(ROOT/'docs/MENU-SHADOW.md','docs/MENU-SHADOW.md')
    bundle.write(ROOT/'docs/MENU-RESPONSIVENESS.md','docs/MENU-RESPONSIVENESS.md')
    bundle.write(ROOT/'docs/STABILITY-TEST.md','docs/STABILITY-TEST.md')
    bundle.write(ROOT/'tools/inspect-panels.ps1','tools/inspect-panels.ps1')
    bundle.write(ROOT/'tools/inspect-uxp.ps1','tools/inspect-uxp.ps1')
    for notice in sorted((ROOT/'licenses').glob('*.txt')):bundle.write(notice,'licenses/'+notice.name)
    for source,target in ((ROOT/'native/fonts/OFL-1.1.txt','licenses/fonts-OFL-1.1.txt'),(ROOT/'native/fonts/COPYRIGHT.txt','licenses/fonts-COPYRIGHT.txt'),(ROOT/'native/vendor/imgui/LICENSE.txt','licenses/imgui.txt'),(ROOT/'native/vendor/json/LICENSE.MIT','licenses/json.txt'),(ROOT/'native/vendor/manifest.json','licenses/native-manifest.json')):bundle.write(source,target)
output.with_suffix('.zip.sha256').write_text(sha(output)+'  '+output.name+'\n','ascii')
print('Built unified backend:',output)
if output_dir == ROOT / 'dist' and (output_dir / 'public-release.json').is_file():
    from tools.dist_retention import clean_dist
    clean_dist()
