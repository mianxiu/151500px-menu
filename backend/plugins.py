"""Versioned JSX packages: preview, atomic activation, rollback, update feed."""
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import uuid
import zipfile
from urllib.parse import urlparse
from tornado.httpclient import AsyncHTTPClient, HTTPRequest
from .settings import atomic_json
from .commands import REGISTRY
from .version import APP_VERSION

PLUGIN_ID = "photoshop-menu-actions"
FILES = ("select_all_layer_in_group.jsx", "color_orange.jsx", "move_to_top_or_bottom.jsx")
MAX_PACKAGE = 5 * 1024 * 1024
# Only the existing COM adapter owns argument binding. A ZIP cannot add
# executable commands, change the dispatch channel or weaken target checks.
SCRIPT_COMMANDS = {
    'select': (FILES[0], 'selection.write', {}),
    'color': (FILES[1], 'label.write', {}),
    'moveToTop': (FILES[2], 'order.write', {'to_top': True}),
    'moveToBottom': (FILES[2], 'order.write', {'to_top': False}),
}


def version(value):
    if not isinstance(value, str) or not re.fullmatch(r"\d+\.\d+\.\d+", value):
        raise ValueError("版本必须为 major.minor.patch")
    return tuple(map(int, value.split(".")))


def _unique_fields(pairs):
    fields = {}
    for key, value in pairs:
        if key in fields:
            raise ValueError('脚本包清单含重复字段')
        fields[key] = value
    return fields


def _contracts(data):
    bounds = data.get('backend', {})
    if not isinstance(bounds, dict) or bounds.keys() - {'min', 'max'}:
        raise ValueError('脚本包后台版本约束无效')
    current = version(APP_VERSION)
    if (('min' in bounds and version(bounds['min']) > current) or
            ('max' in bounds and version(bounds['max']) < current)):
        raise ValueError('脚本包与当前后台版本不兼容')
    commands = {key:dict(file=file, capability=capability, parameters=dict(params))
                for key,(file,capability,params) in SCRIPT_COMMANDS.items()}
    # Compare JSON types as well as values (1 and true compare equal in Python).
    if 'commands' in data and json.dumps(data['commands'],sort_keys=True) != json.dumps(commands,sort_keys=True):
        raise ValueError('脚本包命令、能力或绑定参数与后台不匹配')
    return commands


def discover_commands(data):
    return [dict(id=key, label=REGISTRY[key].label, channel='com-jsx',
                 conditions=REGISTRY[key].conditions, cancellation=REGISTRY[key].cancellation,
                 progress=('capturing','running'), confirmation=REGISTRY[key].expected_result,
                 **contract) for key,contract in _contracts(data).items()]


def _read_package(folder):
    folder = Path(folder)
    raw = (folder / 'manifest.json').read_bytes()
    data = json.loads(raw.decode('utf-8'), object_pairs_hook=_unique_fields)
    if (not isinstance(data,dict) or data.get("id") != PLUGIN_ID or
            type(data.get("api_version")) is not int or data["api_version"] != 1):
        raise ValueError("不是兼容的 151500px-menu 脚本包")
    version(data.get("version"))
    _contracts(data)
    if not isinstance(data.get("sha256"), dict) or set(data["sha256"]) != set(FILES):
        raise ValueError("脚本包文件清单不完整")
    sources = {}
    for name in FILES:
        content = (folder / name).read_bytes()
        if not content or hashlib.sha256(content).hexdigest() != data["sha256"][name]:
            raise ValueError("脚本校验失败：" + name)
        text = content.decode("utf-8")
        if name == FILES[2] and text.count("/*%Bool%*/") != 1:
            raise ValueError("移动脚本缺少唯一的方向参数标记")
        sources[name] = text
    return data, sources, hashlib.sha256(raw).hexdigest()


def manifest(folder):
    return _read_package(folder)[0]


def bind_scripts(sources):
    from photoshop_action.baseJsxInit import jsxFilesBooleanStr
    result = {}
    for key, (name, _, params) in SCRIPT_COMMANDS.items():
        text = sources[name]
        if params:
            text = jsxFilesBooleanStr(text, params['to_top'])
            if '/*%Bool%*/' in text:
                raise ValueError('移动脚本方向参数无法绑定')
        result[key] = text
    return result


def verified_scripts(folder):
    return bind_scripts(_read_package(folder)[1])


class Plugins:
    def __init__(self, root, builtin):
        self.root, self.builtin = Path(root), Path(builtin)
        self.root.mkdir(parents=True, exist_ok=True)
        self.state_path = self.root / "state.json"
        self.state = json.loads(self.state_path.read_text(encoding="utf-8")) if self.state_path.exists() else {"active": "builtin", "history": []}
        self.update = None
        manifest(self.folder())

    def folder(self, token=None):
        token = token or self.state["active"]
        if token == "builtin":
            return self.builtin
        if not re.fullmatch(r"[a-f0-9]{32}", token):
            raise ValueError("无效的脚本包标识")
        return self.root / "versions" / token

    def status(self):
        folder = self.folder()
        active = manifest(folder)
        builtin = active if folder == self.builtin else manifest(self.builtin)
        return self._status(active,builtin,self.state,self.update)

    @staticmethod
    def _status(active,builtin,state,update=None):
        return {"active": active, "builtin": builtin["version"], "commands": discover_commands(active),
                "installed": state["active"] != "builtin", "can_rollback": bool(state["history"]),
                "update": update}

    def prepare(self, payload):
        if not payload or len(payload) > MAX_PACKAGE:
            raise ValueError("脚本包必须小于 5 MiB")
        token = uuid.uuid4().hex
        folder = self.root / "staging" / token
        try:
            with zipfile.ZipFile(io.BytesIO(payload)) as archive:
                names = archive.namelist()
                if len(names) != 4 or set(names) != {"manifest.json", *FILES}:
                    raise ValueError("ZIP 必须只包含 manifest.json 和三个指定的 JSX 文件")
                if sum(info.file_size for info in archive.infolist()) > MAX_PACKAGE:
                    raise ValueError("解压后的脚本包过大")
                folder.mkdir(parents=True)
                for info in archive.infolist():
                    if (info.external_attr >> 16) & 0o170000 == 0o120000:
                        raise ValueError("脚本包不能包含符号链接")
                    (folder / info.filename).write_bytes(archive.read(info))
            data, sources, digest = _read_package(folder)
            bind_scripts(sources)
            if version(data["version"]) <= version(manifest(self.folder())["version"]):
                raise ValueError("升级包版本必须高于当前版本；恢复旧版请使用回滚")
            atomic_json(folder.with_suffix('.json'), {'manifest_sha256':digest})
            return {"token": token, "manifest": data, "commands":discover_commands(data),
                    "message": "脚本包校验通过，等待安装"}
        except Exception:
            if folder.exists():
                shutil.rmtree(folder)
            raise

    def prepared_folder(self, token):
        if not isinstance(token, str) or not re.fullmatch(r"[a-f0-9]{32}", token):
            raise ValueError("无效的安装预览")
        return self.root / "staging" / token

    def install(self, token, *, with_scripts=False):
        folder = self.prepared_folder(token)
        data, sources, digest = _read_package(folder)
        receipt = folder.with_suffix('.json')
        if not receipt.is_file() or json.loads(receipt.read_text(encoding='utf-8')) != {'manifest_sha256':digest}:
            raise ValueError('预览后的脚本包已改变，请重新导入')
        scripts = bind_scripts(sources)
        if version(data["version"]) <= version(manifest(self.folder())["version"]):
            raise ValueError("升级包版本已过期，请重新预览")
        destination = self.folder(token)
        destination.parent.mkdir(parents=True, exist_ok=True)
        new = {"active": token, "history": self.state["history"] + [self.state["active"]]}
        # Finish all fallible reads before publishing the pointer. The status
        # and scripts must describe the very same validated package.
        status = self._status(data,manifest(self.builtin),new)
        os.replace(folder, destination)
        try:
            atomic_json(self.state_path, new)
        except Exception:
            os.replace(destination, folder)
            raise
        self.state = new
        self.update = None
        try:
            receipt.unlink(missing_ok=True)
        except OSError:
            pass  # Staged files are already gone. Never report an activated package as failed.
        return (status, scripts) if with_scripts else status

    def restore(self, builtin=False, *, with_scripts=False):
        if builtin:
            target = "builtin"
            history = self.state["history"] + [self.state["active"]] if self.state["active"] != target else self.state["history"]
        else:
            if not self.state["history"]:
                raise ValueError("没有可回滚版本")
            target, history = self.state["history"][-1], self.state["history"][:-1]
        data, sources, _ = _read_package(self.folder(target))
        scripts = bind_scripts(sources)
        new = {"active": target, "history": history}
        status = self._status(data,data if target=='builtin' else manifest(self.builtin),new)
        atomic_json(self.state_path, new)
        self.state = new
        self.update = None
        return (status, scripts) if with_scripts else status

    def export(self):
        folder = self.folder()
        stream = io.BytesIO()
        with zipfile.ZipFile(stream, "w", zipfile.ZIP_DEFLATED) as archive:
            for name in ("manifest.json", *FILES):
                archive.write(folder / name, name)
        return stream.getvalue()

    async def check(self, url):
        if not url:
            raise ValueError("请先在设置中填写更新清单 HTTPS 地址")
        client = AsyncHTTPClient(force_instance=True, max_body_size=MAX_PACKAGE)
        try:
            response = await client.fetch(HTTPRequest(url, request_timeout=15, follow_redirects=False))
            data = json.loads(response.body)
            if data.get("id") != PLUGIN_ID:
                raise ValueError("更新清单的插件 ID 不匹配")
            version(data.get("version"))
            parsed = urlparse(data.get("url", ""))
            if parsed.scheme != "https" or not parsed.hostname or parsed.username or parsed.password:
                raise ValueError("更新包必须使用 HTTPS 地址")
            if not isinstance(data.get("sha256"), str) or not re.fullmatch(r"[a-f0-9]{64}", data["sha256"]):
                raise ValueError("更新清单缺少 SHA256")
            self.update = {**data, "available": version(data["version"]) > version(manifest(self.folder())["version"])}
            return self.update
        finally:
            client.close()

    async def download(self):
        if not self.update or not self.update["available"]:
            raise ValueError("请先检查可用更新")
        update = dict(self.update)
        client = AsyncHTTPClient(force_instance=True, max_body_size=MAX_PACKAGE)
        try:
            response = await client.fetch(HTTPRequest(update["url"], request_timeout=30, follow_redirects=False))
            if hashlib.sha256(response.body).hexdigest() != update["sha256"]:
                raise ValueError("更新包 SHA256 不匹配")
            preview = self.prepare(response.body)
            if preview["manifest"]["version"] != update["version"]:
                raise ValueError("更新包版本与清单不匹配")
            return preview
        finally:
            client.close()
