"""Versioned command contracts shared by the API and COM execution path."""
from dataclasses import asdict, dataclass
from types import MappingProxyType

from .layer_labels import LABEL_ACTIONS


ACTIONS = {
    "select": {"label": "选择组内图层", "shortcut": "CapsLock+A"},
    "color": {"label": "橙色图层标签", "shortcut": "CapsLock+C"},
    "moveToTop": {"label": "移到顶部", "shortcut": "CapsLock+W"},
    "moveToBottom": {"label": "移到底部", "shortcut": "CapsLock+S"},
}
QUICK_ACTIONS = {
    'layer.new': {'label':'新建空白图层'},
    'layer.solid': {'label':'新建纯色填充图层'},
    'layer.group': {'label':'选中图层打组'},
    'adjustment.curves': {'label':'新建曲线调整图层'},
    'adjustment.hueSaturation': {'label':'新建色相饱和度调整图层'},
    'adjustment.colorBalance': {'label':'新建色彩平衡调整图层'},
    'adjustment.blackWhite': {'label':'新建黑白调整图层'},
}
# Only creation commands that do not consume an existing layer selection.
DOCUMENT_CREATIONS = frozenset((
    'layer.new','layer.solid','adjustment.curves','adjustment.hueSaturation',
    'adjustment.colorBalance','adjustment.blackWhite',
))
CAPS_ACTIONS = {
    "collapseGroups":{"label":"折叠所在组"},
    "moveDocumentTop":{"label":"移到文档顶部"}, "moveDocumentBottom":{"label":"移到文档底部"},
    "selectAbove":{"label":"单选上一个图层"}, "selectBelow":{"label":"单选下一个图层"},
    "extendAbove":{"label":"向上扩展图层多选"}, "extendBelow":{"label":"向下扩展图层多选"},
    "moveUp":{"label":"上移一层"}, "moveDown":{"label":"下移一层"},
    "copyStyle":{"label":"复制图层样式"}, "pasteStyle":{"label":"粘贴图层样式"},
    "editStyle":{"label":"打开图层样式"},
    "convertSmartObject":{"label":"转换为智能对象"},
    "convertSmartObjectsIndividually":{"label":"逐层转智能对象"},
    "renameLayer":{"label":"重命名图层"},
}
SHAPE_TOOLS = {
    'tool.rectangle': {'label': '矩形工具'},
    'tool.ellipse': {'label': '椭圆工具'},
    'tool.triangle': {'label': '三角形工具'},
    'tool.polygon': {'label': '多边形工具'},
    'tool.line': {'label': '直线工具'},
    'tool.pen': {'label': '形状钢笔'},
}
PAINT_PARTS = {'Fill':'填充','Stroke':'描边','StrokeColor':'描边颜色','FillStyle':'填充和图层样式'}
PAINT_CLIPBOARD = {'shape.'+verb+part:{'label':label+title}
                   for verb,label in (('copy','复制'),('paste','粘贴')) for part,title in PAINT_PARTS.items()}
COMMANDS = {**PAINT_CLIPBOARD,**CAPS_ACTIONS,**ACTIONS, **LABEL_ACTIONS, **QUICK_ACTIONS, **SHAPE_TOOLS,'shape.paint':{'label':'调整形状填充与描边'},
    'layer.focus':{'label':'定位图层'},
    'layer.moveToTarget':{'label':'剪切移动图层'},
    'view.screenMode':{'label':'切换屏幕模式'},
    'layer.frame':{'label':'聚焦所选图层'},
    'text.proof':{'label':'读取排版草稿画布'},
    'text.replace':{'label':'文本查找替换'},
    'text.split':{'label':'拆分文字图层'},
    'text.object':{'label':'写回矢量文字对象'},
    'shape.copyPaint':{'label':'复制形状填充与描边'},'shape.pastePaint':{'label':'粘贴形状填充与描边'},
    'gradient.pasteLayers':{'label':'粘贴渐变'}}


@dataclass(frozen=True)
class Command:
    id: str
    label: str
    expected_result: str
    version: int = 2
    channel: str = "com-jsx"
    conditions: tuple = ("photoshop-connected", "document-open", "action-focus", "not-busy")
    target_document: str = "captured-id; same-COM-instance; cancel-if-active-document-changed"
    target_layers: str = "captured-selection-ids-and-active-layer; cancel-if-changed"
    cancellation: str = "before-dispatch-only; running COM cannot be interrupted"
    recovery: str = "no-auto-retry; inspect Photoshop after timeout or failure"
    parameters: tuple = ()


INTERNAL_COMMANDS = MappingProxyType({
    'layer.arrange': Command('layer.arrange','混合与阵列','copies-group-and-source-read-back',channel='uxp-local-files'),
    'gradient.restoreTool': Command('gradient.restoreTool','恢复渐变导航前的工具','tool-view-and-selection-read-back',channel='uxp-local-files'),
    'layer.thumbnail': Command('layer.thumbnail','生成图层缩略图','temporary-document-closed; original-selection-preserved',channel='uxp-local-files'),
    'gradient.effect': Command('gradient.effect','编辑叠加渐变','gradient-overlay-style-and-layer-read-back',channel='uxp-local-files'),
    'gradient.map': Command('gradient.map','编辑渐变映射','gradient-map-and-history-read-back',channel='uxp-local-files'),
    'stability.internal': Command('stability.internal','隔离稳定性测试','owned-document-only; verified-readback',channel='uxp-local-files'),
})
REGISTRY = MappingProxyType({
    **{
    name: Command(name, info["label"],
                  "selected-layer-colors-read-back" if name in LABEL_ACTIONS else "script-returned; document-effect-not-verified")
    for name, info in COMMANDS.items() if name not in QUICK_ACTIONS and name not in CAPS_ACTIONS and name not in SHAPE_TOOLS
    },
    **{name:Command(name,info['label'],'selection-style-or-order-read-back' if name in CAPS_ACTIONS else 'created-layer-kind-and-group-members-read-back',
        channel='uxp-local-files') for name,info in {**QUICK_ACTIONS,**CAPS_ACTIONS}.items()},
    **{name:Command(name,info['label'],'current-tool-read-back',channel='uxp-local-files')
       for name,info in SHAPE_TOOLS.items()},
    'document.recent': Command('document.recent','按最近预设新建文档','new-document-dimensions-returned',
        channel='uxp-local-files', conditions=('uxp-ready','photoshop-home','action-focus','not-busy'),
        target_document='captured-UXP-session-and-document-set; cancel-if-changed', target_layers='not-applicable'),
    'shape.paint':Command('shape.paint','调整形状填充与描边','paint-and-vector-identity-read-back',
        channel='uxp-local-files',parameters=('revision','fill','stroke')),
    'view.screenMode':Command('view.screenMode','切换屏幕模式','current-mode-read-back; native-menu-command-posted',channel='com-win32'),
    'layer.frame':Command('layer.frame','聚焦所选图层','view-and-selection-read-back; document-content-unchanged',channel='uxp-local-files'),
    'layer.moveToTarget':Command('layer.moveToTarget','剪切移动图层','full-tree-parents-and-selection-read-back',channel='uxp-local-files',parameters=('source_ids','target_ids','placement')),
    'layer.focus':Command('layer.focus','定位图层','destination-and-selection-read-back',channel='uxp-local-files'),
    'text.proof':Command('text.proof','读取排版草稿画布','text-composite-and-rollback-read-back',channel='uxp-local-files'),
    'text.replace':Command('text.replace','文本查找替换','text-style-and-layout-read-back',channel='uxp-local-files'),
    'text.split':Command('text.split','拆分文字图层','text-style-position-and-order-read-back',channel='uxp-local-files'),
    'text.object':Command('text.object','写回矢量文字对象','vector-pdf-source-metadata-and-selection-read-back',channel='uxp-local-files'),
    'dimension.apply':Command('dimension.apply','写入尺寸标注图层组','vector-and-text-group-xmp-read-back',channel='uxp-local-files'),
    **{name:Command(name,COMMANDS[name]['label'],'native-paint-path-mask-order-read-back',channel='uxp-local-files')
       for name in (*PAINT_CLIPBOARD,'shape.copyPaint','shape.pastePaint','gradient.pasteLayers')},
})


def shape_tool_style(params):
    if not isinstance(params,dict) or set(params)!={'fill','stroke','width','dash'}:
        raise ValueError('形状工具设置无效')
    def color(value):
        if value is None:return None
        if isinstance(value,list) and len(value)==3 and all(type(c) is int and 0<=c<=255 for c in value):
            return list(value)
        if isinstance(value,dict) and value.get('kind') in ('gradient','pattern') and value.get('enabled') is True:
            from .shape_paint import paint
            return paint(value)
        raise ValueError('形状工具颜色无效')
    if (params['fill'] is None and params['stroke'] is None or
            type(params['width']) not in (int,float) or not .1<=params['width']<=1000 or
            params['dash'] not in ('solid','dashed')):
        raise ValueError('形状工具颜色或描边设置无效')
    return {**params,'fill':color(params['fill']),'stroke':color(params['stroke'])}


def validate_command(name, params=None):
    if not isinstance(name, str) or name not in REGISTRY and name not in INTERNAL_COMMANDS:
        raise ValueError("未知的图层操作")
    if name=='layer.moveToTarget' and params is not None:
        from .layer_move import move_params
        move_params(params)
    elif name in SHAPE_TOOLS and params is not None and params!={}:
        shape_tool_style(params)
    elif name=='shape.paint' and params is not None:
        from .shape_paint import parameters
        parameters(params)
    elif params is not None and (not isinstance(params, dict) or params):
        raise ValueError("此命令不接受参数")
    return REGISTRY.get(name) or INTERNAL_COMMANDS[name]


def command_contracts():
    return [asdict(command) for command in REGISTRY.values()]
