"""Validated, atomic local settings shared by the service and native menu."""
import copy
import json
import os
import re
import time
from pathlib import Path
from urllib.parse import urlparse

DEFAULT_GRADIENT_TINT = '#58c778'
DEFAULTS = {"enabled": True, "menu_width": 360, "menu_height": 300, "render_mode":"cpu", "remote_compatibility": False,
            "gradient_layer_tint": DEFAULT_GRADIENT_TINT, "gradient_direct_overlay": True,
            "shortcut_prefix": "capslock", "shortcut_corner_tip": True, "auto_restore_tab_chrome": True,
            "right_click_open": False, "ime_hook": True,
            "right_click_hide": False, "open_control_on_start": False, "update_url": "",
            "shortcuts": {"toggle": "tab", "hide": "esc", "select": "capslock+a",
                          "color": "", "moveToTop": "", "moveToBottom": "",
                          "selectAbove":"capslock+w", "selectBelow":"capslock+s",
                          "extendAbove":"shift+capslock+w", "extendBelow":"shift+capslock+s",
                          "moveUp":"", "moveDown":"",
                          "copyShapeFill":"capslock+d", "copyStyle":"capslock+c", "pasteStyle":"capslock+v", "editStyle":"capslock+f",
                          "convertSmartObject":"f5", "cutMove":"capslock+x", "renameLayer":"f2",
                          "collapseGroups":"capslock+g"}}
KEYS = {"tab": 9, "esc": 27, "space": 32, "capslock": 20, "`": 192, "ctrl": 17, "shift": 16, "alt": 18,
        "xbutton1": 5, "xbutton2": 6, **{f"f{i}": 111+i for i in range(1, 25)},
        **{chr(i).lower(): i for i in range(65, 91)}, **{str(i): 48+i for i in range(10)}}
MODIFIERS = {16, 17, 18, 91, 92}
ALIASES = {160: 16, 161: 16, 162: 17, 163: 17, 164: 18, 165: 18}


PREFIX_KEYS = ("capslock", "tab", "`", "space", "xbutton1", "xbutton2", *(f"f{i}" for i in range(1,25)))


def follow_prefix(shortcuts, previous, old, new):
    """Only migrate prefix tokens. Keep explicit edits, disabled commands and unrelated bindings."""
    result = dict(shortcuts)
    if old == new:
        return result
    for name, value in shortcuts.items():
        if not isinstance(value, str) or value != previous.get(name):
            continue
        parts = value.strip().lower().split("+")
        if old in parts[:-1]:
            result[name] = "+".join([new if key == old else key for key in parts[:-1]] + parts[-1:])
    return result


def chord(value):
    if not isinstance(value, str):
        raise ValueError("快捷键必须为文本")
    if not value.strip():return ()
    names = value.lower().strip().split("+")
    if not names or any(name not in KEYS for name in names) or len(set(names)) != len(names):
        raise ValueError("快捷键支持 ctrl/alt/shift/capslock/tab 加字母、数字、F1–F24、鼠标侧键、`、Space、Esc")
    if any(name not in ("ctrl", "alt", "shift", *PREFIX_KEYS) for name in names[:-1]):
        raise ValueError("请使用修饰键或已设置的组合功能键")
    if names[-1] in ("ctrl", "alt", "shift") or (names[-1] == "capslock" and len(names) > 1):
        raise ValueError("快捷键需要一个触发键")
    if len(names) == 1 and names[-1] not in (*PREFIX_KEYS, "esc") and not names[-1].startswith("f"):
        raise ValueError("单键快捷键仅支持 CapsLock、Tab、`、Esc、Space、F1–F24、鼠标侧键")
    return tuple(KEYS[name] for name in names)


def shortcut_issues(shortcuts, prefix="capslock", *, previous=None):
    """Return row codes and save errors using the same chord and conflict rules."""
    issues = {}
    seen = {}
    for name, value in shortcuts.items():
        if name in ("moveUp", "moveDown"):
            continue
        try:
            keys = chord(value)
            parts = value.strip().lower().split("+")
            if any(k not in ("ctrl","alt","shift","tab",prefix) for k in parts[:-1]):
                raise ValueError("组合键前缀与当前组合功能键不一致")
            if name != 'toggle' and parts[-1] == prefix and prefix != 'capslock':
                raise ValueError("触发键不能占用组合功能键")
            if name == 'toggle' and parts[-1] == prefix and prefix != 'capslock':
                raise ValueError("菜单键与组合功能键不能相同")
            if name != 'toggle' and any(k.startswith('xbutton') for k in parts[-1:]):
                raise ValueError("鼠标侧键只能用作菜单键或组合功能键")
            if not previous or previous.get(name)!=value:
                mods=set(parts[:-1])
                if (('alt' in mods and parts[-1] in ('tab','f4','esc','space')) or
                        ('ctrl' in mods and parts[-1]=='esc') or
                        (prefix=='capslock' and {'ctrl','alt','capslock'}<=mods)):
                    raise ValueError("该组合保留给系统，不能绑定为插件快捷键")
                if name!='toggle' and parts==[prefix]:
                    raise ValueError("组合功能键不能同时用作单键操作")
                # These workspace routes run before configurable bindings.
                # Keep the historical menu-only editStyle = F assignment.
                if (parts[-1]=='f' and mods.issubset({'ctrl','shift'}) and
                        (mods or name!='editStyle')):
                    raise ValueError("该按键已用于图层聚焦、隔离、搜索或切换屏幕模式")
        except ValueError as error:
            incomplete = isinstance(value, str) and value.rstrip().endswith("+")
            issues[name] = ("incomplete" if incomplete else "invalid", str(error))
            continue
        if not keys:
            if name in ("toggle", "hide"):
                issues[name] = ("required", "唤出与收起快捷键不能为空")
            continue
        identity = tuple(sorted(keys[:-1])) + keys[-1:]
        if identity in seen:
            conflict = ("conflict", "快捷键不能重复")
            issues[name] = conflict
            issues.setdefault(seen[identity], conflict)
        else:
            seen[identity] = name
    return issues


def validate(data, *, previous=None):
    if isinstance(data,dict):
        data={k:v for k,v in data.items() if k!='t_key_hook'}
        data={"render_mode":"cpu","remote_compatibility":False,"ime_hook":DEFAULTS['ime_hook'],"gradient_layer_tint":DEFAULT_GRADIENT_TINT,
              "gradient_direct_overlay":DEFAULTS['gradient_direct_overlay'],"shortcut_corner_tip":DEFAULTS['shortcut_corner_tip'],
              "shortcut_prefix":DEFAULTS["shortcut_prefix"],"auto_restore_tab_chrome":DEFAULTS['auto_restore_tab_chrome'],**data}
    if not isinstance(data, dict) or set(data) != set(DEFAULTS):
        raise ValueError("设置字段不完整或包含未知字段")
    result = copy.deepcopy(data)
    tint = result['gradient_layer_tint']
    if not isinstance(tint,str) or tint and not re.fullmatch(r'#[0-9a-fA-F]{6}',tint):
        raise ValueError('渐变图层高亮颜色必须为六位十六进制 RGB')
    result['gradient_layer_tint'] = tint.lower()
    if result['render_mode'] not in ('auto','gpu','cpu'):raise ValueError('渲染模式必须为自动、GPU或CPU')
    for key in ("enabled", "right_click_open", "right_click_hide", "open_control_on_start", "remote_compatibility", "gradient_direct_overlay", "ime_hook", "shortcut_corner_tip", "auto_restore_tab_chrome"):
        if type(result[key]) is not bool:
            raise ValueError("开关必须为布尔值")
    # Retain the field for existing settings clients, but never take over PS's menu.
    result['right_click_open'] = False
    # The compact gradient editor is retained internally for compatibility.
    result['gradient_direct_overlay'] = True
    for key, low, high in (("menu_width", 300, 1200), ("menu_height", 240, 1000)):
        if type(result[key]) is not int or not low <= result[key] <= high:
            raise ValueError(f"{key} 必须为 {low}–{high} 的整数")
    if not isinstance(result["update_url"], str):
        raise ValueError("更新地址必须为文本")
    url = result["update_url"].strip()
    if url:
        parsed = urlparse(url)
        if parsed.scheme != "https" or not parsed.hostname or parsed.username or parsed.password:
            raise ValueError("更新清单必须使用不含账号密码的 HTTPS 地址")
    result["update_url"] = url
    shortcuts = result["shortcuts"]
    if isinstance(shortcuts,dict) and 'cutMove' not in shortcuts:
        occupied={value.strip().lower() for value in shortcuts.values() if isinstance(value,str)}
        shortcuts['cutMove']='' if 'capslock+x' in occupied else 'capslock+x'
    if isinstance(shortcuts,dict) and 'copyShapeFill' not in shortcuts:
        occupied={value.strip().lower() for value in shortcuts.values() if isinstance(value,str)}
        shortcuts['copyShapeFill']='' if 'capslock+d' in occupied else 'capslock+d'
    if isinstance(shortcuts,dict) and 'renameLayer' not in shortcuts:
        occupied={value.strip().lower() for value in shortcuts.values() if isinstance(value,str)}
        shortcuts['renameLayer']='' if 'f2' in occupied else 'f2'
    if isinstance(shortcuts,dict) and 'collapseGroups' not in shortcuts:
        key=str(result['shortcut_prefix']).strip().lower()+'+g'
        occupied={value.strip().lower() for value in shortcuts.values() if isinstance(value,str)}
        shortcuts['collapseGroups']='' if key in occupied else key
    if not isinstance(shortcuts, dict) or set(shortcuts) != set(DEFAULTS["shortcuts"]):
        raise ValueError("快捷键设置不完整")
    # User removed step movement shortcuts; these remain menu-only commands.
    shortcuts['moveUp'] = shortcuts['moveDown'] = ''
    prefix = result["shortcut_prefix"]
    if not isinstance(prefix,str) or prefix.strip().lower() not in PREFIX_KEYS:
        raise ValueError("组合功能键支持 CapsLock、Tab、反引号、Space、F1–F24、XButton1 和 XButton2")
    result["shortcut_prefix"] = prefix.strip().lower()
    issues = shortcut_issues(shortcuts, result["shortcut_prefix"],previous=previous)
    if issues:
        raise ValueError(next(iter(issues.values()))[1])
    for name, value in shortcuts.items():
        if value.strip():
            shortcuts[name] = value.lower().strip()
    return result


def publish_json(temporary,path):
    deadline=time.monotonic()+.25
    while True:
        try:
            os.replace(temporary, path)
            return
        except PermissionError as error:
            if getattr(error,'winerror',None) not in (5,32) or time.monotonic()>=deadline:raise
            time.sleep(.004)


def atomic_json(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")
    publish_json(temporary,path)


class Settings:
    def __init__(self, path):
        self.path = Path(path)
        if self.path.exists():
            data = json.loads(self.path.read_text(encoding="utf-8"))
            # Migrate the additive invocation setting without dropping unknown fields.
            if isinstance(data, dict):
                if "right_click_open" not in data and data.get("menu_width")==420 and data.get("menu_height")==360:
                    data["menu_width"], data["menu_height"] = 360, 300
                data.setdefault("right_click_open", DEFAULTS["right_click_open"])
                shortcuts = data.get('shortcuts', {})
                legacy = {'select':'capslock+a','color':'tab+a','moveToTop':'tab+w','moveToBottom':'tab+s'}
                if 'shortcut_prefix' not in data and isinstance(shortcuts, dict) and all(shortcuts.get(k)==v for k,v in legacy.items()):
                    for key in ('color','moveToTop','moveToBottom'):
                        shortcuts[key] = DEFAULTS['shortcuts'][key]
            shortcuts=data.get('shortcuts',{})
            if isinstance(shortcuts,dict):
                if 'convertSmartObject' not in shortcuts:
                    # F5 now belongs to conversion. Later explicit edits keep
                    # their saved assignments, including disabling this key.
                    for key,value in list(shortcuts.items()):
                        if isinstance(value,str) and value.strip().lower()=='f5':shortcuts[key]=''
                # Only replace stock legacy collisions; retain custom chords.
                for key,old in {'color':'capslock+c','moveToTop':'capslock+w','moveToBottom':'capslock+s'}.items():
                    if ('shortcut_prefix' not in data or 'copyStyle' not in shortcuts) and shortcuts.get(key)==old:shortcuts[key]=''
                for key,value in DEFAULTS['shortcuts'].items():
                    if key not in shortcuts and key!='collapseGroups':
                        # validate() assigns the group shortcut using the saved prefix.
                        # Existing custom assignments win over new stock keys.
                        shortcuts[key]=value if not value or value not in {v.strip().lower() for v in shortcuts.values() if isinstance(v,str)} else ''
            self.data = validate(data,previous=shortcuts)
        else:
            self.data = copy.deepcopy(DEFAULTS)

    def save(self, data):
        if isinstance(data,dict) and isinstance(data.get('shortcuts'),dict):
            old = self.data['shortcut_prefix']
            new = data.get('shortcut_prefix',old)
            if isinstance(new,str):
                new = new.strip().lower()
                data = {**data,'shortcut_prefix':new,
                        'shortcuts':follow_prefix(data['shortcuts'],self.data['shortcuts'],old,new)}
        data = validate(data,previous=self.data['shortcuts'])
        atomic_json(self.path, data)
        self.data = data
        return copy.deepcopy(data)

    def get(self):
        return copy.deepcopy(self.data)
