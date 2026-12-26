"""Convert PyInstaller's onedir EXE into a unified single-EXE native launcher."""
import argparse
import importlib.util
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from PyInstaller.archive.readers import CArchiveReader
import win32api
from backend.version import APP_VERSION


MANIFEST_XML = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security>
      <requestedPrivileges>
        <requestedExecutionLevel level="asInvoker" uiAccess="false"/>
      </requestedPrivileges>
    </security>
  </trustInfo>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{e2011457-1546-43c5-a5fe-008deee3d3f0}"/>
      <supportedOS Id="{35138b9a-5d96-4fbd-8e2d-a2440225f93a}"/>
      <supportedOS Id="{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}"/>
      <supportedOS Id="{1f676c76-80e1-4239-95bb-83d0f6d0da78}"/>
      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
    </application>
  </compatibility>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
    </windowsSettings>
  </application>
  <dependency>
    <dependentAssembly>
      <assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0" processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
    </dependentAssembly>
  </dependency>
</assembly>
"""


BOOT_TEMPLATE = """\"\"\"Bootstrap frozen Python backend from PyInstaller PYZ inside UnifiedLauncher.\"\"\"
import marshal
import os
import sys

SCRIPTS = {scripts!r}


def run():
    main_mod = sys.modules['__main__']
    ns = main_mod.__dict__
    ns.setdefault('__name__', '__main__')
    ns.setdefault('__package__', None)
    archive_root = os.path.dirname(__file__)
    for name in SCRIPTS:
        raw = __loader__.get_data(os.path.join(archive_root, '_scripts', name + '.marshal'))
        code = marshal.loads(raw)
        ns['__file__'] = os.path.join(sys._MEIPASS, name + '.py')
        try:
            exec(code, ns)
        except SystemExit as exc:
            value = exc.code
            if value is None:
                return 0
            if isinstance(value, int):
                return value
            try:
                sys.stderr.write(str(value) + '\\n')
            except Exception:
                pass
            return 1
    return 0
"""


def _extract_pyinstaller_payload(pyi_exe: Path, internal_dir: Path) -> None:
    reader = CArchiveReader(str(pyi_exe))
    pyz_written = False
    scripts = []
    pyc_header = importlib.util.MAGIC_NUMBER + struct.pack('<III', 0, 0, 0)
    boot_zip_path = internal_dir / 'pyi_boot.zip'
    with zipfile.ZipFile(boot_zip_path, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for name, entry in reader.toc.items():
            typecode = entry[4]
            if typecode == 'z':
                (internal_dir / 'PYZ.pyz').write_bytes(reader.extract(name))
                pyz_written = True
            elif typecode == 'm':
                raw = reader.extract(name)
                zf.writestr(name.replace('.', '/') + '.pyc', pyc_header + raw)
            elif typecode == 's':
                raw = reader.extract(name)
                zf.writestr(f'_scripts/{name}.marshal', raw)
                scripts.append(name)
        if not pyz_written:
            raise RuntimeError('PyInstaller executable did not contain a PYZ archive')
        if not scripts or scripts[-1] != 'main':
            raise RuntimeError(f'Unexpected PyInstaller bootstrap script sequence: {scripts}')
        zf.writestr('_pyi_unified_boot.py', BOOT_TEMPLATE.format(scripts=scripts).encode('utf-8'))


def _compile_launcher(output_exe: Path) -> None:
    gxx = shutil.which('g++.exe') or shutil.which('g++')
    windres = shutil.which('windres.exe') or shutil.which('windres')
    if not gxx or not windres:
        raise RuntimeError('MinGW g++ and windres are required to build unified 151500px-menu.exe')

    parts = [int(p) for p in APP_VERSION.split('.')]
    ver_comma = f'{parts[0]},{parts[1]},{parts[2]},0'
    res_dir = ROOT / '.runtime/build-res'
    tmp_dir = res_dir / 'tmp'
    tmp_dir.mkdir(parents=True, exist_ok=True)
    build_env = {**os.environ, 'TEMP': str(tmp_dir), 'TMP': str(tmp_dir), 'TMPDIR': str(tmp_dir)}
    manifest_path = res_dir / 'UnifiedLauncher.manifest'
    manifest_path.write_text(MANIFEST_XML, encoding='utf-8')
    icon_path = (ROOT / 'native/assets/icon.ico').resolve().as_posix()
    manifest_posix = manifest_path.resolve().as_posix()

    rc_path = res_dir / 'UnifiedLauncher.rc'
    res_path = res_dir / 'UnifiedLauncher.res'
    rc_path.write_text(
        f'1 ICON "{icon_path}"\n'
        f'1 24 "{manifest_posix}"\n'
        f'1 VERSIONINFO\n'
        f'FILEVERSION {ver_comma}\n'
        f'PRODUCTVERSION {ver_comma}\n'
        f'FILEFLAGSMASK 0x3fL\n'
        f'FILEFLAGS 0x0L\n'
        f'FILEOS 0x40004L\n'
        f'FILETYPE 0x1L\n'
        f'FILESUBTYPE 0x0L\n'
        f'BEGIN\n'
        f'    BLOCK "StringFileInfo"\n'
        f'    BEGIN\n'
        f'        BLOCK "040904B0"\n'
        f'        BEGIN\n'
        f'            VALUE "CompanyName", "151500px-menu"\n'
        f'            VALUE "FileDescription", "151500px-menu"\n'
        f'            VALUE "FileVersion", "{APP_VERSION}"\n'
        f'            VALUE "InternalName", "151500px-menu"\n'
        f'            VALUE "OriginalFilename", "151500px-menu.exe"\n'
        f'            VALUE "ProductName", "151500px-menu"\n'
        f'            VALUE "ProductVersion", "{APP_VERSION}"\n'
        f'        END\n'
        f'    END\n'
        f'    BLOCK "VarFileInfo"\n'
        f'    BEGIN\n'
        f'        VALUE "Translation", 0x0409, 1200\n'
        f'    END\n'
        f'END\n',
        encoding='ascii',
    )
    subprocess.run([windres, str(rc_path), '-O', 'coff', '-o', str(res_path)], check=True, env=build_env)

    temp_exe = output_exe.with_name('151500px-menu.unified.tmp.exe')
    try:
        subprocess.run(
            [
                gxx, '-std=c++17', '-O2', '-s',
                '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                '-Wall', '-Wextra', '-static', '-mwindows', '-municode',
                str(ROOT / 'native/UnifiedLauncher.cpp'),
                str(res_path),
                '-o', str(temp_exe),
                '-lshell32',
            ],
            check=True,
            env=build_env,
        )
        temp_exe.replace(output_exe)
    finally:
        temp_exe.unlink(missing_ok=True)


def _verify_version_info(exe: Path) -> None:
    parts = [int(p) for p in APP_VERSION.split('.')]
    info = win32api.GetFileVersionInfo(str(exe), '\\')
    expected = ((parts[0] << 16) | parts[1], parts[2] << 16)
    if (info['FileVersionMS'], info['FileVersionLS']) != expected:
        raise RuntimeError(f'FileVersion mismatch on {exe}')
    translations = win32api.GetFileVersionInfo(str(exe), '\\VarFileInfo\\Translation')
    prefix = f'\\StringFileInfo\\{translations[0][0]:04x}{translations[0][1]:04x}\\'
    if win32api.GetFileVersionInfo(str(exe), prefix + 'OriginalFilename') != '151500px-menu.exe':
        raise RuntimeError('OriginalFilename mismatch on unified launcher')
    if win32api.GetFileVersionInfo(str(exe), prefix + 'ProductName') != '151500px-menu':
        raise RuntimeError('ProductName mismatch on unified launcher')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dist-dir', type=Path, default=ROOT / 'dist/151500px-menu')
    args = parser.parse_args()
    dist_dir = args.dist_dir.resolve()
    exe = dist_dir / '151500px-menu.exe'
    internal_dir = dist_dir / '_internal'
    if not exe.is_file() or not internal_dir.is_dir():
        raise RuntimeError(f'Expected PyInstaller onedir output at {dist_dir}')
    _extract_pyinstaller_payload(exe, internal_dir)
    _compile_launcher(exe)
    _verify_version_info(exe)
    print(f'Built unified launcher: {exe} ({exe.stat().st_size} bytes)')


if __name__ == '__main__':
    main()
