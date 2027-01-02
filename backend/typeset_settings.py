"""Persist view preferences without serializing any document or draft."""

from copy import deepcopy
from .settings import atomic_json
import json


DEFAULTS={'background':0,'rgb':[1.0,1.0,1.0],'zoom':1.0,'scope':0}
TABLE_PRESETS={
    '电商参数三线表': {'header':True,'header_bold':True,'border_style':'three-line','border_width':1,
                  'border_color':[49,60,77],'padding':8},
    '浅灰斑马纹': {'header':True,'header_fill':[227,233,243],'header_bold':True,'fill':[255,255,255],
                'alternate_fill':[245,247,250],'border_style':'horizontal','border_color':[205,211,222]},
    '极简无框标签': {'mode':'tags','fill':[233,238,246],'radius':16,'padding':9,'tag_border':False},
    '流式胶囊标签': {'mode':'flow-tags','pill':True,'flow_wrap':True,'flow_align':'left',
                'gap_x':10,'gap_y':10,'padding_sides':[7,16,7,16],
                'fill':[232,240,254],'text_color':[30,78,176],'tag_border':False},
    '描边徽章标签': {'mode':'flow-tags','pill':True,'flow_wrap':True,'flow_align':'left',
                'gap_x':8,'gap_y':8,'padding_sides':[6,14,6,14],
                'border_color':[58,108,212],'border_width':1.5,'text_color':[34,82,176],'tag_border':True},
    '深色高亮标签': {'mode':'flow-tags','radius':6,'flow_wrap':True,'flow_align':'left',
                'gap_x':8,'gap_y':8,'padding_sides':[6,12,6,12],
                'fill':[32,36,46],'text_color':[245,247,252],'tag_border':False},
    '规格键值卡片': {'mode':'grid','first_column_header':True,'first_column_bold':True,
                'first_column_fill':[242,245,250],'fill':[255,255,255],
                'border_style':'horizontal','border_color':[220,225,234],'radius':8,'padding':10},
    '卡片宫格矩阵': {'mode':'tags','fill':[248,249,252],'border_color':[214,220,232],'border_width':1,
                'radius':10,'margin':6,'padding':12,'tag_border':True},
}


def new_text_style(value):
    if not isinstance(value,dict) or set(value)-{'font','family','size'}:
        raise ValueError('新建文字样式无效')
    for field,limit in (('font',200),('family',160)):
        if field in value and (not isinstance(value[field],str) or not 1<=len(value[field])<=limit or
                               any(ord(c)<32 for c in value[field])):
            raise ValueError('新建文字字体无效')
    if 'family' in value and 'font' not in value:
        raise ValueError('新建文字缺少字体名称')
    if 'size' in value and (type(value['size']) not in (int,float) or not .01<=value['size']<=1296):
        raise ValueError('新建文字字号无效')
    return dict(value)


def validate(value):
    if (not isinstance(value,dict) or set(value)-{'new_text_style'}!=set(DEFAULTS) or
            type(value['background']) is not int or not 0<=value['background']<=2 or
            type(value['scope']) is not int or not 0<=value['scope']<=3 or
            type(value['zoom']) not in (int,float) or not .25<=value['zoom']<=8 or
            not isinstance(value['rgb'],list) or len(value['rgb'])!=3 or
            any(type(channel) not in (int,float) or not 0<=channel<=1 for channel in value['rgb'])):
        raise ValueError('排版视图设置无效')
    result={**value,'rgb':list(value['rgb'])}
    if 'new_text_style' in value:result['new_text_style']=new_text_style(value['new_text_style'])
    return result


def load(path):
    try:
        value=json.loads(path.read_text('utf-8'))
        try:return validate(value)
        except ValueError:
            if not isinstance(value,dict) or 'new_text_style' not in value:raise
            return validate({key:item for key,item in value.items() if key!='new_text_style'})
    except (OSError,ValueError):return validate(DEFAULTS)


def save(path,value):
    preferences=validate(DEFAULTS if value is None else value)
    if 'new_text_style' not in preferences:
        previous=load(path).get('new_text_style')
        if previous:preferences['new_text_style']=previous
    atomic_json(path,preferences)
    return preferences


def validate_style(entry):
    from .text_tools import CHARACTER_STYLES,PARAGRAPH_STYLES,typography
    if not isinstance(entry,dict) or set(entry)!={'kind','values'} or entry['kind'] not in ('character','paragraph','combined'):
        raise ValueError('排版预设格式无效')
    values=typography(entry['values'])
    fields={'character':CHARACTER_STYLES,'paragraph':PARAGRAPH_STYLES,'combined':(*CHARACTER_STYLES,*PARAGRAPH_STYLES)}
    if set(values)-set(fields[entry['kind']]):raise ValueError('排版预设包含其他范围的属性')
    if entry['kind']=='combined' and (not set(values).intersection(CHARACTER_STYLES) or not set(values).intersection(PARAGRAPH_STYLES)):
        raise ValueError('组合预设需要可保存的字符和段落属性')
    return {'kind':entry['kind'],'values':values}


def load_styles(path):
    try:
        raw=json.loads(path.read_text('utf-8'))
        if not isinstance(raw,dict) or len(raw)>64:raise ValueError('排版预设超出上限')
        return {name:validate_style(entry) for name,entry in raw.items()
                if 1<=len(name)<=48 and not any(ord(c)<32 for c in name)}
    except (OSError,ValueError):return {}


def style_name(name):
    if not isinstance(name,str) or not 1<=len(name.strip())<=48 or any(ord(c)<32 for c in name):
        raise ValueError('请输入 1 至 48 个字符的样式名称')
    return name.strip()


def save_style(path,name,entry):
    name=style_name(name)
    styles=load_styles(path)
    if name not in styles and len(styles)>=64:raise ValueError('排版预设最多可保存 64 个')
    styles[name]=validate_style(entry)
    atomic_json(path,styles)
    return styles


def edit_style(path, name, *, rename_to=None):
    styles=load_styles(path)
    name=style_name(name)
    if name not in styles:
        raise ValueError('样式预设已改变，请重新选择')
    if rename_to is not None:
        replacement=style_name(rename_to)
        if replacement!=name and replacement in styles:
            raise ValueError('已有同名预设，请输入其他名称')
        styles={(replacement if key==name else key):entry for key,entry in styles.items()}
    else:
        styles.pop(name)
    atomic_json(path,styles)
    return styles


def _table_preset_style(value):
    from .text_object import table_style
    if not isinstance(value,dict) or {'weights','alignments','row_weights','cell_fills','cell_text_colors','cell_border_colors','cell_bolds','merges'} & value.keys():
        raise ValueError('表格预设只保存外观样式，不包含行高、列宽、列对齐、合并或单格样式')
    return table_style(value,0)


def _table_preset_name(value):
    if not isinstance(value,str) or not 1<=len(value.strip())<=48 or any(
            ord(c)<32 or 0xd800<=ord(c)<=0xdfff for c in value):
        raise ValueError('请输入 1 至 48 个字符的表格预设名称')
    return value.strip()


def _saved_table_presets(path):
    try:
        raw=json.loads(path.read_text('utf-8'))
    except FileNotFoundError:
        return {}
    if not isinstance(raw,dict) or len(raw)>64:
        raise ValueError('已保存的表格预设无效')
    for name,style in raw.items():
        if _table_preset_name(name)!=name or name in TABLE_PRESETS:
            raise ValueError('已保存的表格预设名称无效')
        _table_preset_style(style)
    return raw


def _table_preset_library(saved):
    return {**{name:{'builtin':True,'style':deepcopy(style)} for name,style in TABLE_PRESETS.items()},
            **{name:{'builtin':False,'style':style} for name,style in saved.items()}}


def load_table_presets(path):
    try:
        return _table_preset_library(_saved_table_presets(path))
    except (OSError, ValueError):
        return _table_preset_library({})


def edit_table_presets(path, command):
    operations={'save':{'action','name','style'},'rename':{'action','name','new_name'},'delete':{'action','name'}}
    action=command.get('action') if isinstance(command,dict) else None
    if not isinstance(action,str) or action not in operations or set(command)!=operations[action]:
        raise ValueError('表格预设操作无效')
    name=_table_preset_name(command['name'])
    if name in TABLE_PRESETS:
        raise ValueError('内置表格预设无法修改')
    try:
        saved=_saved_table_presets(path)
    except (OSError, ValueError) as error:
        raise ValueError('无法读取已保存的表格预设，原文件已保留') from error
    if action=='save':
        if name in saved:
            raise ValueError('已有同名表格预设')
        if len(saved)>=64:
            raise ValueError('最多可保存 64 个自定义表格预设')
        saved[name]=_table_preset_style(command['style'])
    elif name not in saved:
        raise ValueError('表格预设已不存在')
    elif action=='rename':
        new_name=_table_preset_name(command['new_name'])
        if new_name in TABLE_PRESETS or new_name in saved:
            raise ValueError('已有同名表格预设')
        saved[new_name]=saved.pop(name)
        name=new_name
    else:
        del saved[name]
        name=''
    atomic_json(path,saved)
    return _table_preset_library(saved),name
