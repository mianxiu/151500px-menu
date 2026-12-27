"""Install the bundled Photoshop diagnostic filter and its matching UXP receiver."""
import hashlib
import json
import os
from pathlib import Path
import stat
import struct

from .paths import ROOT
from .plugins import version
from .photoshop_version import installed_paths
from .settings import atomic_json
from .uxp_management import photoshop_running
from .uxp_registration import UxpRegistration, create_plugin_temp
from .version import APP_VERSION


BUNDLE = ROOT / 'tools/photoshop-filter-probe'
PLUGIN_ID = 'com.15100px.menu.filter-probe'
# Newest digest last. Keep released digests to recognize earlier installations.
REVISIONS = {
    '151500px-TextFilterProbe.8bf': ('e0a40835a26efd69d69a99c8342601fc57027c39a766d3d9d58853ab210c7a8b',),
    '151500px-TextFilterReply.8li': ('784fbbd76dc7135a3fc8848ddb40c015cbf7857975554fb7ff9b168bbd8844d9',
                                      '076e689efb0678e33ae517654ac464682d94ee810891029fa32a62a12c996994',
                                      'b5c71969378e83eedaad650d832f4efdb1206b801ee613222023ff1d12f46194'),
    'main.js': ('4eae569dc10e97f33f69296b969fe9f0aae034228f7a131fff0323252c8db13a',),
    'manifest.json': ('d04ff6b8be73a6b5300070a97185473b46b0514308c3fb1f51097aa0ae7433db',
                      'd48127c97eb1fccea9f2d280e806f39f0d6bdf35ce7f91b239f92e5875c06445',
                      '0274f1e4e0cd41a04ec6b0bd99fbdea985b75cc01b6165ac837da2057cc2d976'),
}
NATIVE = ('151500px-TextFilterReply.8li', '151500px-TextFilterProbe.8bf')
RECEIVER = ('main.js', 'manifest.json')


def digest(name, data):
    if name in RECEIVER:
        data = data.replace(b'\r\n', b'\n')
    return hashlib.sha256(data).hexdigest()


def supported_folders(executables):
    folders = []
    for exe in executables:
        # Relocated Adobe installations can have a junction above Photoshop.exe.
        # Bind the plug-in directory to the actual x64 host before inspecting it.
        exe = exe.resolve(strict=True)
        with exe.open('rb') as stream:
            if stream.read(2) != b'MZ':
                continue
            stream.seek(60)
            offset = stream.read(4)
            if len(offset) != 4:
                continue
            stream.seek(struct.unpack('<I', offset)[0])
            if stream.read(6) != b'PE\0\0\x64\x86':
                continue
        folder = exe.parent / 'Plug-ins'
        if folder.is_dir() and exe.name.casefold() == 'photoshop.exe':
            folders.append(folder)
    return list(dict.fromkeys(folders))


def plain_path(path):
    for item in (path, *path.parents):
        try:
            info = item.lstat()
        except FileNotFoundError:
            continue
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError(f'插件路径包含链接，已保留：{item}')


def changes(folder, names, source, *, force=False):
    plan = []
    for name in names:
        payload = (source / name).read_bytes()
        if digest(name, payload) != REVISIONS[name][-1]:
            raise ValueError(f'内置滤镜文件校验失败：{name}')
        path = folder / name
        plain_path(path)
        try:
            before = path.read_bytes()
        except FileNotFoundError:
            before = None
        if before is not None:
            existing = digest(name, before)
            if existing == REVISIONS[name][-1] and not force:
                continue
            if existing not in REVISIONS[name]:
                raise ValueError(f'同名文件已被修改，已保留：{path}')
        plan.append((path, before, payload))
    return plan


def replace_file(path, expected, content):
    plain_path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary = create_plugin_temp(path)
    try:
        with os.fdopen(fd, 'wb') as stream:
            if content is not None:
                stream.write(content)
                stream.flush()
                os.fsync(stream.fileno())
        if (path.read_bytes() if path.exists() else None) != expected:
            raise RuntimeError(f'安装期间文件已变化：{path}')
        if content is None:
            path.unlink()
        elif expected is None:
            # On Windows rename fails if another installer created this name.
            os.rename(temporary, path)
        else:
            os.replace(temporary, path)
    finally:
        Path(temporary).unlink(missing_ok=True)


class FilterWriteDenied(PermissionError):
    """The destination whose ordinary write failed, after rollback."""


def install(plan, running, register=lambda: None):
    written = []
    try:
        for path, before, payload in plan:
            if running():
                raise RuntimeError('请关闭 Photoshop，后台会继续安装滤镜')
            try:
                replace_file(path, before, payload)
            except PermissionError as error:
                raise FilterWriteDenied(error.errno, str(error), str(path)) from error
            written.append((path, before, payload))
            if path.read_bytes() != payload:
                raise RuntimeError(f'滤镜安装校验失败：{path}')
        if running():
            raise RuntimeError('请关闭 Photoshop，后台会继续安装滤镜')
        register()
    except Exception:
        # If the host started, leave only known revisions for the closed-host retry.
        if not running():
            for path, before, payload in reversed(written):
                replace_file(path, payload, before)
        raise


def native_plan(folders, *, force=False):
    return [change for folder in folders for change in changes(folder, NATIVE, BUNDLE / 'bin', force=force)]


def authorize_machine_install(plan, running):
    """Prefer self-elevated 151500px-menu.exe (shows PS MENU icon in UAC); fallback to IFileOperation."""
    from .elevated_install import authorize_batched_install, can_self_elevate
    if can_self_elevate():
        authorize_batched_install([('filter', plan)], running)
        return
    import pythoncom
    from win32com.shell import shell, shellcon
    pythoncom.CoInitialize()
    try:
        for path, before, payload in plan:
            if running():
                raise RuntimeError('请关闭 Photoshop，后台会继续安装滤镜')
            source = BUNDLE / 'bin' / path.name
            plain_path(path)
            if source.read_bytes() != payload or (path.read_bytes() if path.exists() else None) != before:
                raise RuntimeError(f'安装期间文件已变化：{path}')
            operation = pythoncom.CoCreateInstance(shell.CLSID_FileOperation, None,
                                                   pythoncom.CLSCTX_ALL, shell.IID_IFileOperation)
            operation.SetOperationFlags(shellcon.FOFX_SHOWELEVATIONPROMPT)
            item = shell.SHCreateItemFromParsingName(str(source), None, shell.IID_IShellItem)
            folder = shell.SHCreateItemFromParsingName(str(path.parent), None, shell.IID_IShellItem)
            operation.CopyItem(item, folder, path.name)
            operation.PerformOperations()
            if operation.GetAnyOperationsAborted() or not path.exists() or path.read_bytes() != payload:
                raise RuntimeError('Windows 未完成滤镜安装，请检查插件目录和授权状态')
    finally:
        pythoncom.CoUninitialize()


class FilterInstall:
    def __init__(self, runtime, receiver):
        self.settings = runtime / 'filter-auto-install.json'
        self.consent_pending = runtime / 'filter-consent-pending.json'
        self.receiver = receiver
        self.registration = UxpRegistration(receiver.parents[2] / 'PluginsInfo/v1/PS.json', receiver, PLUGIN_ID)
        self.next_check = 0
        self.state = {'phase': 'idle', 'message': ''}
        self.inspection = {'hosts': [], 'installation': 'unknown'}

    def read_settings(self):
        try:
            data = json.loads(self.settings.read_text('utf-8'))
        except FileNotFoundError:
            return {'enabled': True}
        if not isinstance(data, dict) or type(data.get('enabled')) is not bool:
            raise ValueError('滤镜自动安装设置无效')
        return data

    def enabled(self):
        try:
            return self.read_settings()['enabled']
        except (ValueError, OSError):
            return False

    def enable_after_update(self):
        """Called under the filter lock by the running service, including offline upgrades."""
        data = self.read_settings()
        if 'backend_version' in data and version(data['backend_version']) >= version(APP_VERSION):
            return data['enabled']
        # Old settings had only an enabled flag. The first upgraded service
        # consumes that migration once, before any Windows prompt can start.
        self.consent_pending.unlink(missing_ok=True)
        atomic_json(self.settings, {**data, 'enabled': True, 'backend_version': APP_VERSION})
        self.next_check = 0
        return True

    def set_enabled(self, enabled):
        if type(enabled) is not bool:
            raise ValueError('滤镜自动安装选项无效')
        atomic_json(self.settings, {'enabled': enabled, 'backend_version': APP_VERSION})
        self.next_check = 0
        self.state = {'phase': 'idle' if enabled else 'disabled', 'message': ''}
        if enabled:
            self.consent_pending.unlink(missing_ok=True)

    def step(self, folders, running, authorize=False, *, inspect_only=False):
        hosts = []
        try:
            if not folders:
                self.inspection = {'hosts': [], 'installation': 'unsupported'}
                self.state = {'phase': 'unsupported', 'message': '未找到 x64 Photoshop 的 Plug-ins 目录，无法安装诊断滤镜'}
                return
            if self.receiver.is_dir() and any(p.name not in RECEIVER for p in self.receiver.iterdir()):
                raise ValueError(f'滤镜接收端目录含有其他文件，已保留：{self.receiver}')
            native = []
            for folder in folders:
                plan = changes(folder, NATIVE, BUNDLE / 'bin')
                hosts.append({'path': str(folder), 'name': folder.parent.name,
                              'installation': self.file_status(plan, len(NATIVE))})
                native.extend(plan)
            receiver = changes(self.receiver, RECEIVER, BUNDLE / 'uxp')
            manifest = json.loads((BUNDLE / 'uxp/manifest.json').read_bytes())
            index = self.registration.status(manifest)
            if index['state'] in ('invalid', 'disabled'):
                raise ValueError(index['error'] or '滤镜接收端在 Photoshop 中已禁用')
            registration = self.registration.prepare(manifest)
            installation = self.file_status(native + receiver, len(folders) * len(NATIVE) + len(RECEIVER))
            if installation == 'installed' and registration[1] is not None:
                installation = 'partial'
            self.inspection = {'hosts': list(hosts), 'installation': installation}
            if native or receiver or registration[1] is not None:
                if self.consent_pending.exists() and not authorize:
                    self.state = {'phase': 'permission', 'message': '请在后台点击「授权安装滤镜」重试'}
                    return
                if inspect_only or running():
                    self.state = {'phase': 'waiting', 'message': '保存并关闭 Photoshop 后，后台会自动安装诊断滤镜'}
                    return
                try:
                    install(native + receiver, running, lambda: self.registration.commit(registration))
                except FilterWriteDenied as error:
                    if Path(error.filename) not in {path for path, _, _ in native} or running():
                        raise
                    # Record before opening Windows UI. Cancellation or a service
                    # restart must not open another prompt on the next poll.
                    atomic_json(self.consent_pending, {'pending': True})
                    self.state = {'phase': 'authorizing', 'message': '请在 Windows 授权窗口确认安装诊断滤镜'}
                    try:
                        authorize_machine_install(native_plan(folders), running)
                    except Exception as cause:
                        self.state = {'phase': 'permission', 'message': '请在后台点击「授权安装滤镜」重试', 'detail': str(cause)}
                        return
                    native = native_plan(folders)
                    if native:
                        raise RuntimeError('授权后滤镜文件校验未通过')
                    receiver = changes(self.receiver, RECEIVER, BUNDLE / 'uxp')
                    install(receiver, running, lambda: self.registration.commit(registration))
            if not inspect_only:
                self.consent_pending.unlink(missing_ok=True)
            self.inspection = {'hosts': [dict(item, installation='installed') for item in hosts], 'installation': 'installed'}
            self.state = {'phase': 'current', 'message': '诊断滤镜及接收端已安装，文件与后台一致'}
        except PermissionError as error:
            self.inspection = {'hosts': hosts, 'installation': 'unknown'}
            self.state = {'phase': 'permission', 'message': '安装诊断滤镜需要目录写入权限', 'detail': str(error)}
        except Exception as error:
            self.inspection = {'hosts': hosts, 'installation': 'unknown'}
            self.state = {'phase': 'error', 'message': '诊断滤镜安装未完成', 'detail': str(error)}

    def check(self, authorize=False, *, inspect_only=False):
        try:
            self.step(supported_folders(installed_paths()), photoshop_running, authorize, inspect_only=inspect_only)
        except Exception as error:
            self.inspection = {'hosts': [], 'installation': 'unknown'}
            self.state = {'phase': 'error', 'message': '诊断滤镜安装未完成', 'detail': str(error)}

    @staticmethod
    def file_status(plan, count):
        if not plan:
            return 'installed'
        missing = sum(before is None for _, before, _ in plan)
        if missing == count:
            return 'missing'
        return 'partial' if missing else 'outdated'
