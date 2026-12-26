"""Photoshop discovery. Host version metadata is diagnostic only."""
import os
from pathlib import Path
import re

# A syntactically valid host declaration for the shared Adobe registration.
# Do not use this value as a product eligibility test.
MIN_PHOTOSHOP_TEXT = '1.0.0'

def version_tuple(value):
    if not isinstance(value,str) or not re.fullmatch(r'\d+(?:\.\d+){1,3}',value):
        raise ValueError('无法识别 Photoshop 版本')
    parts=tuple(int(p) for p in value.split('.'))
    return (parts+(0,0,0))[:3]

def exe_version(path):
    import win32api
    value=win32api.GetFileVersionInfo(str(path),'\\')
    return '.'.join(str(n) for n in (value['FileVersionMS']>>16,value['FileVersionMS']&65535,value['FileVersionLS']>>16))

def installed_paths(explicit=None):
    if explicit:return [Path(explicit)]
    candidates=[]
    import winreg
    def locations(hive, view, root, field, display_prefix=None):
        try:
            with winreg.OpenKey(hive,root,0,winreg.KEY_READ|view) as key:
                for i in range(winreg.QueryInfoKey(key)[0]):
                    try:
                        with winreg.OpenKey(key,winreg.EnumKey(key,i)) as entry:
                            if display_prefix and not str(winreg.QueryValueEx(entry,'DisplayName')[0]).startswith(display_prefix):
                                continue
                            location=winreg.QueryValueEx(entry,field)[0]
                            if isinstance(location,str) and location.strip(' "'):
                                yield Path(os.path.expandvars(location.strip(' "')))/'Photoshop.exe'
                    except OSError:
                        continue
        except OSError:
            return

    for hive in (winreg.HKEY_LOCAL_MACHINE,winreg.HKEY_CURRENT_USER):
        for view in (winreg.KEY_WOW64_64KEY,winreg.KEY_WOW64_32KEY):
            candidates.extend(locations(hive,view,r'SOFTWARE\Adobe\Photoshop','ApplicationPath'))
            candidates.extend(locations(hive,view,r'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall','InstallLocation','Adobe Photoshop'))
    for name in ('ProgramFiles','ProgramW6432','ProgramFiles(x86)'):
        if os.environ.get(name):
            candidates.extend((Path(os.environ[name])/'Adobe').glob('Adobe Photoshop*/Photoshop.exe'))
    return list(dict.fromkeys(p for p in candidates if p.is_file()))

def check_install_hosts(paths):
    found=[]
    for path in paths:
        path=Path(path)
        if path.name.casefold()!='photoshop.exe' or not path.is_file():
            continue
        try:
            version=exe_version(path)
        except Exception:
            # GetFileVersionInfo also raises pywintypes.error for missing resources.
            version=None
        found.append({'path':str(path),'version':version})
    if not found:
        raise RuntimeError('未找到 Photoshop.exe，自定义目录可用 --photoshop-exe 指定实际安装路径')
    return found
