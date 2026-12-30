"""Small immutable UXP selection cache; menu opening never performs IPC."""
import time
from .tasks import TaskCancelled
from .commands import QUICK_ACTIONS, CAPS_ACTIONS, SHAPE_TOOLS, DOCUMENT_CREATIONS
from .wall_clock import wall_time_ms

DOCUMENT_CREATION_MASK=sum(1<<i for i,name in enumerate(QUICK_ACTIONS) if name in DOCUMENT_CREATIONS)

KINDS={'unknown':0,'none':0,'background':1,'pixel':2,'group':3,'text':4,'smart':5,
       'shape-fill':6,'adjustment':7,'mixed':8,'other':9}
LABELS={'unknown':'图层识别待更新','none':'未选择图层','background':'背景图层','pixel':'像素图层',
        'group':'图层组','text':'文字图层','smart':'智能对象','shape-fill':'形状／填充图层',
        'adjustment':'调整图层','mixed':'混合类型','other':'其他图层'}

def unavailable():
    return {'kind':'unknown','mask':0,'label':LABELS['unknown'],'layer_ids':[], 'plugin_time_ms':0}

def fresh(value,now_ms=None):
    age=(wall_time_ms(time.time) if now_ms is None else now_ms)-value.get('plugin_time_ms',0)
    return 0<=age<=2000

def validate(value,session,now_ms=None):
    if not isinstance(value,dict) or value.get('schema')!=1 or value.get('session')!=session:
        return unavailable()
    ids=value.get('layer_ids');kind=value.get('kind');mask=value.get('mask')
    if kind not in KINDS or type(mask) is not int or not 0<=mask<=15 or not isinstance(ids,list) or len(ids)>1024:
        return unavailable()
    if type(value.get('plugin_time_ms')) not in (int,float):return unavailable()
    if any(type(i) is not int or i<=0 for i in ids) or ids!=sorted(set(ids)):
        return unavailable()
    if not fresh(value,now_ms) or ids and type(value.get('document_id')) is not int:
        return unavailable()
    if kind in ('none','unknown') and mask or not ids and mask or value.get('background') and mask&14:
        return unavailable()
    quick=value.get('quick_mask',0)
    if type(quick) is not int or not 0<=quick<=127:
        return unavailable()
    if quick and not ids and (not empty_canvas_target(value) or quick & ~DOCUMENT_CREATION_MASK
                              or type(value.get('selection_count')) is not int):
        return unavailable()
    result={**value,'label':LABELS[kind]}
    groups=result.pop('collapse_group_ids',None)
    if (kind not in ('none','unknown') and isinstance(groups,list) and 0<len(groups)<=len(ids)
            and all(type(i) is int and i>0 for i in groups) and groups==sorted(set(groups))):
        result['collapse_group_ids']=list(groups)
    style=result.pop('style_paint',None)
    invitation=result.pop('gradient_invitation',None)
    if (len(ids)==1 and not value.get('locked') and not value.get('background') and
            (kind=='shape-fill' and invitation in ('convert','split','style') or
             kind in ('pixel','text','group','smart','adjustment') and invitation=='style')):
        result['gradient_invitation']=invitation
        if invitation in ('style','split') and isinstance(style,dict) and style.get('kind')=='gradient':
            from .shape_paint import paint
            try:result['style_paint']=paint(style)
            except (ValueError,TypeError):pass
    map_candidate=result.pop('gradient_map',None)
    if map_candidate is True and kind=='adjustment' and len(ids)==1 and not value.get('locked') and not value.get('background'):
        result['gradient_map']=True
    xmp=result.pop('text_source_xmp',None)
    result.pop('text_source',None)
    result.pop('table_source',None)
    if kind=='smart' and len(ids)==1 and not result.get('locked') and isinstance(xmp,str):
        from .text_object import read,render_hash
        try:
            model=read(xmp);render_hash(xmp)
        except (ValueError,RecursionError):pass
        else:
            result['text_source']=True
            if model['schema']==3:result['table_source']=True
    if 'shape_editor' in value:
        from .shape_paint import metadata,editor_matches
        shape=metadata(value['shape_editor'])
        result['shape_editor']=shape if editor_matches(shape,value) and not value.get('locked') and not value.get('background') else {'available':False}
    return result

def empty_canvas_target(value):
    """Only a positive document snapshot can authorize a tool or creation without a layer."""
    if (isinstance(value,dict) and value.get('kind')=='none' and value.get('layer_ids')==[]
            and isinstance(value.get('session'),str) and value['session']
            and type(value.get('document_id')) is int and value['document_id']>0
            and value.get('active_layer_id') is None and value.get('selection_count',0)==0):
        return {'session':value['session'],'document_id':value['document_id'],'active_layer_id':None,'layer_ids':[]}


def flags(value):
    """Packed into the existing single prepare message, with no new round trip."""
    value=value if fresh(value) else unavailable()
    return (64 | (value['mask']<<8) | (KINDS[value['kind']]<<12) |
            (int(bool(value.get('background')))<<16) |
            (min(255,len(value.get('layer_ids',[])))<<17) |
            (int(bool(value.get('locked')))<<25) |
            (int(value.get('same_parent') is False)<<26) |
            (int(empty_canvas_target(value) is not None)<<27) |
            (value.get('quick_mask',0)<<32) | (int(bool(value.get('collapse_group_ids')))<<39) |
            (int(value.get('text_source') is True)<<58) |
            (int(value.get('table_source') is True)<<60))

def require_menu_target(value,name,target):
    if name=='gradient.pasteLayers':
        if (not value or value.get('kind')!='shape-fill' or value.get('locked') or value.get('background') or
                not 1<=len(value.get('layer_ids',[]))<=128 or
                any(value.get(k)!=target.get(k) for k in ('session','document_id','layer_ids'))):
            raise TaskCancelled('请选择支持渐变的未锁定图层；本次未修改图层')
        return
    if name in ('shape.paint','shape.copyPaint','shape.pastePaint'):
        from .shape_paint import editor_matches
        if (not value or not editor_matches(value.get('shape_editor',{}),value) or value.get('locked')
                or value.get('background') or not value.get('shape_editor',{}).get('available')):
            raise TaskCancelled('颜色／蒙版调整目标不可用，请重新打开菜单')
        if name=='shape.copyPaint' and (len(value.get('layer_ids',[]))!=1 or not value.get('shape_editor',{}).get('vector')):
            raise TaskCancelled('请单选形状图层复制填充与描边')
        if name=='shape.pastePaint' and not value.get('shape_editor',{}).get('vector'):
            raise TaskCancelled('仅支持向形状图层粘贴填充与描边')
        if any(value.get(k)!=target.get(k) for k in ('session','document_id','layer_ids')):raise TaskCancelled('文档或图层选择已改变，请重新打开菜单；本次未修改图层')
        return
    if name in SHAPE_TOOLS and (empty:=empty_canvas_target(value)) is not None:
        if any(k not in target or target[k]!=v for k,v in empty.items()):
            raise TaskCancelled('画布或图层选择已改变，请重新打开菜单')
        return
    if name in CAPS_ACTIONS or name in SHAPE_TOOLS:
        if name=='collapseGroups' and (not value or not value.get('collapse_group_ids')):
            raise TaskCancelled('请选择图层组或组内的图层')
        if name=='convertSmartObjectsIndividually' and (not value or value.get('locked') or value.get('background')):
            raise TaskCancelled('请先解锁要逐层转换的图层')
        if name in ('moveDocumentTop','moveDocumentBottom') and (not value or value.get('locked') or value.get('background') or value.get('same_parent') is False):raise TaskCancelled('请先解锁并选择同一父组内的图层')
        if not value or not value.get('layer_ids') or value.get('kind') in ('unknown','none'):
            raise TaskCancelled('图层状态待确认，请重新打开菜单')
        if name in ('copyStyle','editStyle') and len(value['layer_ids'])!=1:
            raise TaskCancelled('此操作需要单选图层')
        if any(value.get(k)!=target.get(k) for k in ('session','document_id','layer_ids')):
            raise TaskCancelled('菜单目标已改变；本次未修改')
        return
    quick=name in QUICK_ACTIONS
    bit=(1<<list(QUICK_ACTIONS).index(name)) if quick else (2 if name=='color' or name.startswith('label.') else {'select':1,'moveToTop':4,'moveToBottom':8}.get(name,0))
    if quick and value and not value.get('layer_ids'):
        empty=empty_canvas_target(value)
        if (name not in DOCUMENT_CREATIONS or not empty or type(value.get('selection_count')) is not int
                or any(k not in target or target[k]!=v for k,v in empty.items())):
            raise TaskCancelled('画布或图层选择已改变，请重新打开菜单')
    if not value or not value.get('quick_mask' if quick else 'mask',0)&bit:
        raise TaskCancelled('当前菜单的图层操作不可用，请重新打开菜单')
    if any(value.get(k)!=target.get(k) for k in ('session','document_id','layer_ids')):
        raise TaskCancelled('文档或图层选择已改变，请重新打开菜单；本次未修改图层')
