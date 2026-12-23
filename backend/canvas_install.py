"""Automatically install and verify the bundled Photoshop Generator text-canvas companion."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import stat
import struct
import tempfile

from .paths import ROOT
from .plugins import version
from .photoshop_version import installed_paths
from .settings import atomic_json
from .uxp_management import photoshop_running
from .uxp_registration import create_plugin_temp
from .version import APP_VERSION


BUNDLE = ROOT / 'generator/text-canvas'
PLUGIN_FOLDER = '151500px-menu-text-canvas'
FILES = ('main.js', 'package.json', 'text-geometry.jsx')
KNOWN_FILES = set(FILES) | {'connection.json'}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def plain_path(path):
    for item in (path, *path.parents):
        try:
            info = item.lstat()
        except FileNotFoundError:
            continue
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError(f'画布组件路径包含链接，已保留：{item}')


def supported_folders(executables):
    folders = []
    for exe in executables:
        try:
            try:
                exe = exe.resolve(strict=True)
            except PermissionError:
                exe = exe.absolute()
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
        except OSError:
            continue
        generator_builtin = exe.parent / 'Required/Generator-builtin/lib/generator.js'
        folder = exe.parent / 'Plug-ins/Generator'
        if generator_builtin.is_file() and folder.is_dir():
            folders.append(folder)
    return list(dict.fromkeys(folders))


def ensure_pairing(runtime):
    folder = Path(runtime).resolve() / 'text-canvas'
    folder.mkdir(parents=True, exist_ok=True)
    pair = folder / 'pairing'
    if not pair.exists():
        try:
            with pair.open('x', encoding='ascii') as handle:
                handle.write(secrets.token_hex(16))
        except FileExistsError:
            pass
    token = pair.read_text('ascii').strip()
    if len(token) != 32 or any(ch not in '0123456789abcdef' for ch in token):
        raise ValueError('无效的本机画布配对凭据')
    return folder, token


def expected_payloads(runtime, source=BUNDLE):
    folder, token = ensure_pairing(runtime)
    payloads = {name: (Path(source) / name).read_bytes() for name in FILES}
    connection = json.dumps({'folder': str(folder), 'token': token}, ensure_ascii=False, indent=2).encode('utf-8')
    payloads['connection.json'] = connection
    return payloads


def changes(generator_folder, runtime, source=BUNDLE, *, force=False):
    target = Path(generator_folder) / PLUGIN_FOLDER
    plain_path(target)
    payloads = expected_payloads(runtime, source)
    if target.exists():
        if not target.is_dir():
            raise ValueError(f'同名画布组件路径不是目录，已保留：{target}')
        existing_names = {item.name for item in target.iterdir()}
        if not existing_names <= KNOWN_FILES:
            raise ValueError(f'画布组件目录含有其他文件，已保留：{target}')
        pkg = target / 'package.json'
        if pkg.exists():
            try:
                if json.loads(pkg.read_text('utf-8')).get('name') != PLUGIN_FOLDER:
                    raise ValueError(f'同名画布组件身份不匹配，已保留：{target}')
            except (OSError, ValueError, TypeError) as error:
                raise ValueError(f'画布组件描述无效，已保留：{target}') from error
    plan = []
    for name, payload in payloads.items():
        path = target / name
        plain_path(path)
        try:
            before = path.read_bytes()
        except FileNotFoundError:
            before = None
        if before == payload and not force:
            continue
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
            raise RuntimeError(f'画布组件安装期间文件已变化：{path}')
        if content is None:
            path.unlink()
        elif expected is None:
            os.rename(temporary, path)
        else:
            os.replace(temporary, path)
    finally:
        Path(temporary).unlink(missing_ok=True)


class CanvasWriteDenied(PermissionError):
    """The destination whose ordinary write failed, after rollback."""


def install(plan, running):
    written = []
    try:
        for path, before, payload in plan:
            if running():
                raise RuntimeError('请关闭 Photoshop，后台会自动继续安装画布组件')
            try:
                replace_file(path, before, payload)
            except PermissionError as error:
                raise CanvasWriteDenied(error.errno, str(error), str(path)) from error
            written.append((path, before, payload))
            if path.read_bytes() != payload:
                raise RuntimeError(f'画布组件安装校验失败：{path}')
    except Exception:
        if not running():
            for path, before, payload in reversed(written):
                try:
                    replace_file(path, payload, before)
                except OSError:
                    pass
        raise


def authorize_machine_install(plan, running):
    """Prefer self-elevated 151500px-menu.exe (shows PS MENU icon in UAC); fallback to IFileOperation."""
    from .elevated_install import authorize_batched_install, can_self_elevate
    if can_self_elevate():
        authorize_batched_install([('canvas', plan)], running)
        return
    import pythoncom
    from win32com.shell import shell, shellcon

    by_folder = {}
    for path, before, payload in plan:
        by_folder.setdefault(path.parent, []).append((path, before, payload))

    pythoncom.CoInitialize()
    try:
        for target_dir, items in by_folder.items():
            if running():
                raise RuntimeError('请关闭 Photoshop，后台会自动继续安装画布组件')
            plain_path(target_dir)
            with tempfile.TemporaryDirectory() as staging:
                staged_root = Path(staging) / PLUGIN_FOLDER
                staged_root.mkdir()
                for path, before, payload in items:
                    if (path.read_bytes() if path.exists() else None) != before:
                        raise RuntimeError(f'画布组件安装期间文件已变化：{path}')
                    (staged_root / path.name).write_bytes(payload)
                operation = pythoncom.CoCreateInstance(
                    shell.CLSID_FileOperation, None, pythoncom.CLSCTX_ALL, shell.IID_IFileOperation
                )
                operation.SetOperationFlags(shellcon.FOFX_SHOWELEVATIONPROMPT | shellcon.FOF_NOCONFIRMATION)
                if not target_dir.exists():
                    item = shell.SHCreateItemFromParsingName(str(staged_root), None, shell.IID_IShellItem)
                    parent = shell.SHCreateItemFromParsingName(str(target_dir.parent), None, shell.IID_IShellItem)
                    operation.CopyItem(item, parent, PLUGIN_FOLDER)
                else:
                    dest = shell.SHCreateItemFromParsingName(str(target_dir), None, shell.IID_IShellItem)
                    for path, _, _ in items:
                        item = shell.SHCreateItemFromParsingName(str(staged_root / path.name), None, shell.IID_IShellItem)
                        operation.CopyItem(item, dest, path.name)
                operation.PerformOperations()
                if operation.GetAnyOperationsAborted() or any(
                    not path.exists() or path.read_bytes() != payload for path, _, payload in items
                ):
                    raise RuntimeError('Windows 未完成画布组件安装，请检查插件目录和授权状态')
    finally:
        pythoncom.CoUninitialize()


class CanvasInstall:
    def __init__(self, runtime, source=BUNDLE):
        self.runtime = Path(runtime)
        self.source = Path(source)
        self.settings = self.runtime / 'canvas-auto-install.json'
        self.consent_pending = self.runtime / 'canvas-consent-pending.json'
        self.next_check = 0
        self.state = {'phase': 'idle', 'message': ''}
        self.inspection = {'hosts': [], 'installation': 'unknown'}

    def read_settings(self):
        try:
            data = json.loads(self.settings.read_text('utf-8'))
        except FileNotFoundError:
            return {'enabled': True}
        if not isinstance(data, dict) or type(data.get('enabled')) is not bool:
            raise ValueError('画布组件自动安装设置无效')
        return data

    def enabled(self):
        try:
            return self.read_settings()['enabled']
        except (ValueError, OSError):
            return False

    def enable_after_update(self):
        data = self.read_settings()
        if 'backend_version' in data and version(data['backend_version']) >= version(APP_VERSION):
            return data['enabled']
        self.consent_pending.unlink(missing_ok=True)
        atomic_json(self.settings, {**data, 'enabled': True, 'backend_version': APP_VERSION})
        self.next_check = 0
        return True

    def set_enabled(self, enabled):
        if type(enabled) is not bool:
            raise ValueError('画布组件自动安装选项无效')
        atomic_json(self.settings, {'enabled': enabled, 'backend_version': APP_VERSION})
        self.next_check = 0
        self.state = {'phase': 'idle' if enabled else 'disabled', 'message': ''}
        if enabled:
            self.consent_pending.unlink(missing_ok=True)

    @staticmethod
    def file_status(plan, total):
        if not plan:
            return 'installed'
        return 'not_installed' if len(plan) == total else 'partial'

    def step(self, folders, running, authorize=False, *, inspect_only=False):
        hosts = []
        try:
            if not folders:
                self.inspection = {'hosts': [], 'installation': 'unsupported'}
                self.state = {'phase': 'unsupported', 'message': '未找到带 Generator 目录的 x64 Photoshop 安装'}
                return
            total_files = len(FILES) + 1
            plan = []
            for folder in folders:
                host_plan = changes(folder, self.runtime, self.source)
                hosts.append({
                    'path': str(folder),
                    'name': folder.parents[1].name,
                    'installation': self.file_status(host_plan, total_files),
                })
                plan.extend(host_plan)
            installation = self.file_status(plan, len(folders) * total_files)
            self.inspection = {'hosts': list(hosts), 'installation': installation}
            if plan:
                if self.consent_pending.exists() and not authorize:
                    self.state = {'phase': 'permission', 'message': '请在后台点击「授权安装画布组件」重试'}
                    return
                if inspect_only or running():
                    self.state = {'phase': 'waiting', 'message': '保存并关闭 Photoshop 后，后台会自动安装画布背景组件'}
                    return
                try:
                    install(plan, running)
                except CanvasWriteDenied:
                    if running():
                        raise
                    atomic_json(self.consent_pending, {'pending': True})
                    self.state = {'phase': 'authorizing', 'message': '请在 Windows 授权窗口确认安装画布背景组件'}
                    try:
                        authorize_machine_install(plan, running)
                    except Exception as auth_error:
                        self.state = {'phase': 'permission', 'message': '未完成管理员授权，可点击「授权安装画布组件」重试', 'detail': str(auth_error)}
                        return
                    self.consent_pending.unlink(missing_ok=True)
                self.inspection = {
                    'hosts': [{**item, 'installation': 'installed'} for item in hosts],
                    'installation': 'installed',
                }
            self.consent_pending.unlink(missing_ok=True)
            self.state = {'phase': 'installed', 'message': '画布背景组件已安装并核验一致'}
        except Exception as error:
            self.state = {'phase': 'error', 'message': '画布背景组件检查或安装未完成', 'detail': str(error)}

    def check(self, authorize=False, *, inspect_only=False):
        folders = supported_folders(installed_paths())
        self.step(folders, photoshop_running, authorize=authorize, inspect_only=inspect_only)
        return dict(self.state)
