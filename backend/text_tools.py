"""One selected text layer, read-only preview and explicit single-history commit."""
import asyncio
import json
import math
import re
import secrets
from bisect import bisect_left
from .layer_search import require_available
from .operation_target import validate_target
from .text_plan import compute,evaluate,normalize,parameters,units
from . import text_canvas,text_list,text_object,typeset_settings

INDENTS=('startIndent','endIndent','firstLineIndent')
PARAGRAPH_DISTANCES=('spaceBefore','spaceAfter',*INDENTS)
OPENTYPE_SWITCHES=('contextualLigatures','stylisticAlternates','swash','titling','ornaments','fractions','ordinals')
CHARACTER_SWITCHES=('syntheticBold','syntheticItalic','ligature','noBreak',*OPENTYPE_SWITCHES)
PARAGRAPH_SWITCHES=('hyphenate','hyphenateCapitalized','hangingRoman','textEveryLineComposer')
STYLE_SWITCHES=(*CHARACTER_SWITCHES,*PARAGRAPH_SWITCHES)
HYPHENATION={'hyphenateWordSize':(1,99),'hyphenatePreLength':(0,99),'hyphenatePostLength':(0,99),
             'hyphenateLimit':(0,99),'hyphenationZone':(0,1296)}
JUSTIFICATION={'justifyWord':('Word',0,1000),'justifyLetter':('Letter',-100,500),'justifyGlyph':('Glyph',50,200)}
EAST_ASIAN_PARAGRAPH_CHOICES={
    'kinsokuSetName':{'None':'关闭','Soft':'JIS 弱','Hard':'JIS 最大'},
    'mojiKumiName':{'Photoshop6MojiKumiNone':'关闭',**{f'Photoshop6MojiKumiSet{i}':f'组合 {i}' for i in range(1,5)}},
    'burasagari':{'burasagariNone':'关闭','burasagariStandard':'常规','burasagariStrong':'强制'},
    'preferredKinsokuOrder':{'pushIn':'优先挤入','pushOutFirst':'优先推出','pushOut':'仅推出'},
}
STYLE_CHOICES={
    'autoKern':{'metricsKern':'度量','opticalKern':'视觉'},
    'fontCaps':{'normal':'正常','allCaps':'大写','smallCaps':'小型大写'},
    'baseline':{'normal':'正常','superScript':'上标','subScript':'下标'},
    'underline':{'underlineOff':'关闭','underlineOnLeftInVertical':'开启','underlineOnRightInVertical':'开启'},
    'strikethrough':{'strikethroughOff':'关闭','xHeightStrikethroughOn':'开启'},
    'figureStyle':{'normal':'默认','proportionalLining':'比例等高','tabularLining':'等宽等高',
                   'proportionalOldStyle':'比例旧式','tabularOldStyle':'等宽旧式'},
}
OPENTYPE_STYLES={*OPENTYPE_SWITCHES,'figureStyle'}
ADVANCED_STYLES={*STYLE_SWITCHES,*STYLE_CHOICES,'color'}
CHARACTER_STYLES=('fontPostScriptName','size','leading','tracking','baselineShift','horizontalScale','verticalScale',
                  *STYLE_CHOICES,*CHARACTER_SWITCHES,'color')
PARAGRAPH_STYLES=(*PARAGRAPH_DISTANCES,'align',*PARAGRAPH_SWITCHES,*HYPHENATION,*JUSTIFICATION,*EAST_ASIAN_PARAGRAPH_CHOICES)
EXTENDED_STYLES={'baselineShift','horizontalScale','verticalScale','align'}
ALIGNMENT={'left':'左对齐','center':'居中','right':'右对齐','justifyLeft':'两端对齐，末行左',
           'justifyCenter':'两端对齐，末行居中','justifyRight':'两端对齐，末行右','justifyAll':'全部两端对齐'}

def typography(value):
    if not isinstance(value,dict) or not set(value)-{'range'} or set(value)-set((*CHARACTER_STYLES,*PARAGRAPH_STYLES,'range')):
        raise ValueError('排版参数无效')
    result={}
    for key,item in value.items():
        if key in EAST_ASIAN_PARAGRAPH_CHOICES:
            if not isinstance(item,str) or item not in EAST_ASIAN_PARAGRAPH_CHOICES[key]:
                raise ValueError('东亚段落排版选项无效')
            result[key]=item
            continue
        if key=='align':
            if not isinstance(item,str) or item not in ALIGNMENT:raise ValueError('段落对齐无效')
            result[key]=item
            continue
        if key in STYLE_CHOICES:
            if not isinstance(item,str) or item not in STYLE_CHOICES[key]:raise ValueError('字符样式无效')
            result[key]=item
            continue
        if key in STYLE_SWITCHES:
            if type(item) is not bool:raise ValueError('排版开关无效')
            result[key]=item
            continue
        if key in JUSTIFICATION:
            _,low,high=JUSTIFICATION[key]
            if (not isinstance(item,list) or len(item)!=3 or
                    any(type(v) not in (int,float) or not low<=v<=high for v in item) or
                    item!=sorted(item)):
                raise ValueError('两端对齐参数需要按最小、理想、最大排列')
            result[key]=item[:]
            continue
        if key=='color':
            if not isinstance(item,list) or len(item)!=3 or any(type(channel) is not int or not 0<=channel<=255 for channel in item):
                raise ValueError('无效的 RGB 文字颜色')
            result[key]=item[:]
            continue
        if key=='leading' and item=='auto':
            result[key]=item
            continue
        if key=='range':
            if not isinstance(item,list) or len(item)!=2 or any(type(i) is not int for i in item) or not 0<=item[0]<item[1]<=20001:
                raise ValueError('排版选区无效')
            result[key]=list(item)
            continue
        if key=='fontPostScriptName':
            if not isinstance(item,str) or not 1<=len(item)<=200 or any(ord(c)<32 for c in item):
                raise ValueError('字体 PostScript 名称无效')
            result[key]=item
            continue
        if type(item) not in (str,int,float):
            raise ValueError('排版数值无效')
        try:number=float(item)
        except (OverflowError,ValueError):raise ValueError('排版数值无效') from None
        if not math.isfinite(number):raise ValueError('排版数值无效')
        if key in HYPHENATION:
            low,high=HYPHENATION[key]
            if not low<=number<=high or key!='hyphenationZone' and not number.is_integer():
                raise ValueError('断字数值超出范围')
            result[key]=number if key=='hyphenationZone' else int(number)
        elif key=='tracking':
            if not number.is_integer() or abs(number)>1000:raise ValueError('字距范围为 −1000 至 1000')
            result[key]=int(number)
        elif key in (*INDENTS,'baselineShift'):
            if abs(number)>1296 or key in ('startIndent','endIndent') and number<0:raise ValueError('缩进或基线偏移超出范围')
            result[key]=number
        elif key in ('horizontalScale','verticalScale'):
            if not 1<=number<=1000:raise ValueError('字符缩放范围为 1% 至 1000%')
            result[key]=number
        else:
            if not 0<=number<=1296 or key in ('size','leading') and number==0:raise ValueError('字号、行距或段落间距超出范围')
            result[key]=number
    return result


def typography_runs(value):
    if not isinstance(value,list) or not 1<=len(value)<=256:
        raise ValueError('排版草稿需要 1 至 256 组样式')
    return [typography(run) for run in value]


def style_ranges(raw,resolution):
    result={}
    for field,keys in [('textStyle',CHARACTER_STYLES),('paragraphStyle',PARAGRAPH_STYLES)]:
        runs=raw[field+'Range']
        profiles=[]
        root=runs[0][field].get('baseParentStyle') or {}
        for run in runs:
            chain=[run[field]]
            while isinstance(chain[-1].get('baseParentStyle'),dict):chain.append(chain[-1]['baseParentStyle'])
            chain.append(root)
            values={}
            for key in keys:
                item=next((style[key] for style in chain if key in style),None)
                if key in JUSTIFICATION:
                    prefix='justification'+JUSTIFICATION[key][0]
                    triple=[next((style[prefix+part] for style in chain if prefix+part in style),None)
                            for part in ('Minimum','Desired','Maximum')]
                    if all(type(v) in (int,float) for v in triple):item=', '.join(format(v*100,'.6g') for v in triple)
                if key=='leading' and next((style['autoLeading'] for style in chain if 'autoLeading' in style),False):item='自动'
                if key=='align' and isinstance(item,dict):
                    item=ALIGNMENT.get(item.get('_value'))
                if key in STYLE_CHOICES and isinstance(item,dict):
                    item=STYLE_CHOICES[key].get(item.get('_value'))
                if key in EAST_ASIAN_PARAGRAPH_CHOICES:
                    if isinstance(item,dict):
                        item=EAST_ASIAN_PARAGRAPH_CHOICES[key].get(item.get('_value')) if item.get('_enum')==key else None
                    elif key=='mojiKumiName' and item is None and isinstance(run[field].get('kinsokuSetName'),dict):
                        item='关闭'
                if key=='textEveryLineComposer' and type(item) is bool:item='整段' if item else '逐行'
                elif key in STYLE_SWITCHES and type(item) is bool:item='开启' if item else '关闭'
                if key=='color' and isinstance(item,dict) and item.get('_obj')=='RGBColor':
                    channels=(item.get('red'),item.get('grain',item.get('green')),item.get('blue'))
                    if all(type(v) in (int,float) and 0<=v<=255 for v in channels):
                        item='#'+''.join(f'{round(v):02X}' for v in channels)
                if key in ('horizontalScale','verticalScale') and type(item) in (int,float):
                    item=format(item,'.7g')
                if isinstance(item,dict):
                    unit=item.get('_unit');number=item.get('_value')
                    if type(number) in (int,float) and unit in ('pixelsUnit','pointsUnit'):
                        item=format(number*72/resolution if unit=='pixelsUnit' else number,'.7g')
                    else:item=None
                values[key]=str(item) if item is not None else '继承'
            profiles.append({'from':run['from'],'to':run['to'],'values':values})
        result[field]=profiles
    return result


def summarize_ranges(ranges):
    summary={}
    for profiles in ranges.values():
        for key,first in profiles[0]['values'].items():
            summary[key]=first if all(row['values'][key]==first for row in profiles[1:]) else '混合'
    return summary


def style_summary(raw,resolution):
    return summarize_ranges(style_ranges(raw,resolution))


def validate_style_scope(style,saved,args):
    if style.keys() & OPENTYPE_STYLES and not saved.get('opentype_supported'):
        raise ValueError('请更新插件后重新读取 OpenType 设置')
    if (style.keys() & EXTENDED_STYLES or style.get('leading')=='auto') and not saved.get('extended_typography'):
        raise ValueError('请更新插件后重新读取扩展排版选项')
    if (style.keys() & ADVANCED_STYLES or style.get('align','') not in ('','left','center','right')) and not saved.get('advanced_typography'):
        raise ValueError('请更新插件后重新读取字符和段落选项')
    if 'color' in style and not saved.get('text_rgb'):
        raise ValueError('文字取色需要 sRGB 8 位文档')
    if style.keys() & EAST_ASIAN_PARAGRAPH_CHOICES.keys():
        if not saved.get('east_asian_paragraph_supported'):
            raise ValueError('当前 Photoshop 和插件无法写入东亚段落排版')
        if not saved.get('paragraph_indents_supported'):
            raise ValueError('东亚段落排版需要水平段落文字')
    composition=set(HYPHENATION)|set(JUSTIFICATION)|set(PARAGRAPH_SWITCHES)|set(EAST_ASIAN_PARAGRAPH_CHOICES)
    if style.keys() & ({'align','startIndent','firstLineIndent'}|composition) and (
            args.get('operation')=='list' or args.get('list_options') is not None or
            text_list.read(saved.get('list_xmp','')) is not None or
            'scopes' in saved.get('list_xmp','') and text_list.scopes(saved['list_xmp'],saved.get('text'))):
        raise ValueError('列表使用自身的段落对齐、缩进与断字设置')
    if 'align' in style and not saved.get('paragraph_alignment_supported'):
        raise ValueError('段落对齐需要普通水平文字')
    if (style.get('align','').startswith('justify') or style.keys() & composition) and not saved.get('paragraph_indents_supported'):
        raise ValueError('两端对齐和断字需要水平段落文字')
    if style.keys() & (composition-{'hyphenate'}) and not saved.get('typography_runs_supported'):
        raise ValueError('高级段落排版需要更新执行插件并重新读取文本')
    if style.keys() & set(INDENTS) and not saved.get('paragraph_indents_supported'):
        raise ValueError('请重新读取支持段落缩进的普通文字层')
    if 'range' in style and not saved.get('style_scope_supported'):
        raise ValueError('局部排版需要更新执行插件并重新读取文本')


def map_typography(styles,draft,origins):
    encoded=draft.encode('utf-16-le')
    length=len(encoded)//2
    result=[]
    for style in styles:
        if 'range' not in style:
            result.append(style)
            continue
        start,end=style['range']
        if end>length+1 or any(at<length and encoded[at*2+1]&0xfc==0xdc for at in (start,end)):
            raise ValueError('排版选区已改变，请重新选择')
        if origins is not None:
            start,end=bisect_left(origins,start),bisect_left(origins,end)
        if start<end:result.append({**style,'range':[start,end]})
    return result


def font_in_run(style,fallback):
    while isinstance(style,dict):
        if isinstance(style.get('fontPostScriptName'),str):return style['fontPostScriptName']
        style=style.get('baseParentStyle')
    return fallback.get('fontPostScriptName','') if isinstance(fallback,dict) else ''


def mapped_parameters(value,split=False):
    keys={'revision','value','origins','count'}|({'breaks','layout'} if split else set())
    if not split and isinstance(value,dict) and 'text_kind' in value:
        kind=value['text_kind']
        if kind not in ('paint','box') or (kind=='box')!=('box_size' in value) or 'box_shift_x' in value:
            raise ValueError('文字形态草稿无效')
        keys.add('text_kind')
    if not split and isinstance(value,dict) and 'box_size' in value:
        keys.add('box_size');box_dimensions(value['box_size'])
        if 'box_shift_x' in value:
            keys.add('box_shift_x');box_horizontal_shift(value['box_shift_x'])
    if isinstance(value,dict) and 'typography' in value:
        keys.add('typography');value={**value,'typography':typography(value['typography'])}
    if isinstance(value,dict) and 'typography_runs' in value and 'typography' not in value:
        keys.add('typography_runs');value={**value,'typography_runs':typography_runs(value['typography_runs'])}
    if not split and isinstance(value,dict) and 'list_options' in value:
        keys.add('list_options');value={**value,'list_options':text_list.options(value['list_options'])}
    if not split and isinstance(value,dict) and 'kerning' in value:
        keys.add('kerning');value={**value,'kerning':kerning_edits(value['kerning'])}
    if (not isinstance(value,dict) or set(value)!=keys or not isinstance(value['revision'],str) or not 1<=len(value['revision'])<=128 or
            not isinstance(value['value'],str) or not 1<=units(value['value'])<=20000 or '\0' in value['value'] or '\n' in value['value'] or
            type(value['count']) is not int or not 0<=value['count']<=40001 or not isinstance(value['origins'],list) or
            len(value['origins'])!=units(value['value'])+1 or any(type(origin) is not int or not 0<=origin<=20000 or index and origin<value['origins'][index-1] for index,origin in enumerate(value['origins']))):
        raise ValueError('无效的文字预览计划')
    if split:
        split_parameters({'revision':value['revision'],'breaks':value['breaks']})
        if value['breaks'][-1]!=units(value['value']) or value['layout'] not in ('original','lines'):raise ValueError('无效的文字拆分布局')
    return {**value,'origins':list(value['origins']),**({'breaks':list(value['breaks'])} if split else {})}


def box_dimensions(value):
    if not isinstance(value,list) or len(value)!=2 or any(type(side) not in (int,float) or not 1<=side<=100000 for side in value):
        raise ValueError('文字框尺寸超出范围')
    return value


def box_horizontal_shift(value):
    if type(value) not in (int,float) or not -100000<=value<=100000:
        raise ValueError('文字框左边位置超出范围')
    return value


def axis_aligned_object_bounds(frame,document):
    if (not isinstance(frame,list) or len(frame)!=8 or any(type(value) not in (int,float) or not math.isfinite(value) for value in frame)
            or not isinstance(document,list) or len(document)!=2 or any(type(value) is not int or value<=0 for value in document)):
        return None
    left,top,right,y1,x2,y2,x3,bottom=frame
    if right<=left or bottom<=top or max(abs(y1-top),abs(x2-right),abs(x3-left),abs(y2-bottom))>.01:
        return None
    return left,top,right,bottom


def object_text_geometry(raw,canvas,frame,document,style,pdf_bounds=None):
    bounds=axis_aligned_object_bounds(frame,document)
    if bounds is None:return None
    shape=raw['textShape'][0]
    for transform in (raw.get('transform'),shape.get('transform')):
        if transform and any(abs(transform.get(key,expected)-expected)>.00001 for key,expected in (('xx',1),('yy',1),('xy',0),('yx',0),('tx',0),('ty',0))):
            return None
    left,top,right,bottom=bounds
    width,height=right-left,bottom-top
    if pdf_bounds:
        x,y,right,bottom=pdf_bounds
        horizontal,vertical=width/(right-x),height/(bottom-y)
        left-=x*horizontal
        top-=y*vertical
        width,height=canvas['width']*horizontal,canvas['height']*vertical
    click=raw.get('textClickPoint',{})
    anchors=[click.get(key,{}) for key in ('horizontal','vertical')]
    if any(anchor.get('_unit')!='percentUnit' or type(anchor.get('_value')) not in (int,float)
           or not math.isfinite(anchor['_value']) for anchor in anchors):return None
    try:source_em=float(style['size'])*canvas['resolution']/72
    except (TypeError,ValueError,KeyError):return None
    if not math.isfinite(source_em) or source_em<=0:return None
    red,green,blue=(0,0,0)
    color=style.get('color','')
    if re.fullmatch(r'#[0-9A-Fa-f]{6}',color):
        red,green,blue=(int(color[i:i+2],16) for i in (1,3,5))
    x,y=(anchor['_value']/100 for anchor in anchors)
    wrap=shape['char']['_value']=='box'
    pt_to_px=canvas['resolution']/72
    if wrap:
        bounds=shape.get('bounds',{})
        def _edge_pt(value):
            if type(value) in (int,float) and math.isfinite(value):return float(value)
            if isinstance(value,dict) and value.get('_unit') in ('pointsUnit','pixelsUnit'):
                amount=value.get('_value')
                if type(amount) in (int,float) and math.isfinite(amount):
                    return float(amount)/(pt_to_px if value['_unit']=='pixelsUnit' else 1.0)
            return None
        edges=[_edge_pt(bounds.get(key)) for key in ('left','top','right','bottom')]
        if any(edge is None for edge in edges):return None
        l_pt,t_pt,r_pt,b_pt=edges
        size=[r_pt-l_pt,b_pt-t_pt]
        if not all(1<=side<=100000 for side in size):return None
        l,t,r,b=(edge*pt_to_px for edge in edges)
    else:
        l,t=0,-source_em
        r=max(0,(1-x)*canvas['width'])+source_em
        b=max(source_em,(1-y)*canvas['height'])
        size=None
    box=[(left+(x+l/canvas['width'])*width)/document[0],(top+(y+t/canvas['height'])*height)/document[1],
         (left+(x+r/canvas['width'])*width)/document[0],(top+(y+b/canvas['height'])*height)/document[1]]
    result={'box':box,'wrap':wrap,'em':source_em*height/canvas['height']/document[1],'color':[red,green,blue]}
    return (size,result) if text_canvas.valid_text_frame(result) else None


def kerning_edits(rows):
    if not isinstance(rows,list) or not 1<=len(rows)<=256:
        raise ValueError('字偶草稿最多支持 256 个修改')
    last=0
    for row in rows:
        if (not isinstance(row,list) or len(row)!=2 or type(row[0]) is not int or not last<row[0]<20000 or
                row[1] is not None and (type(row[1]) is not int or not -1000<=row[1]<=1000)):
            raise ValueError('字偶位置或数值无效')
        last=row[0]
    return [row[:] for row in rows]


def replace_parameters(value,*,allow_xmp=False):
    if allow_xmp and isinstance(value,dict) and 'list_layout' in value:
        if 'list_xmp' not in value:raise ValueError('列表排版缺少持久标记')
        return {**replace_parameters({key:item for key,item in value.items() if key!='list_layout'},allow_xmp=True),'list_layout':text_list.format_parameters(value['list_layout'])}
    if allow_xmp and isinstance(value,dict) and 'list_xmp' in value:
        text_list.read(value['list_xmp'])
        text_list.scopes(value['list_xmp'])
        base=replace_parameters({key:item for key,item in value.items() if key!='list_xmp'})
        if 'list_options' in base:raise ValueError('无效的列表写入参数')
        return {**base,'list_xmp':value['list_xmp']}
    if isinstance(value,dict) and 'value' in value:return mapped_parameters(value)
    if (not isinstance(value,dict) or set(value)!={'revision','find','replacement'} or
            not isinstance(value['revision'],str) or not 1<=len(value['revision'])<=128 or
            not isinstance(value['find'],str) or not 1<=len(value['find'])<=200 or
            not isinstance(value['replacement'],str) or len(value['replacement'])>500):
        raise ValueError('无效的文本替换参数')
    return dict(value)


def split_parameters(value):
    if isinstance(value,dict) and 'value' in value:return mapped_parameters(value,split=True)
    if (not isinstance(value,dict) or set(value)!={'revision','breaks'} or
            not isinstance(value['revision'],str) or not 1<=len(value['revision'])<=128 or
            not isinstance(value['breaks'],list) or not 2<=len(value['breaks'])<=64 or
            any(type(end) is not int or not 1<=end<=20000 or index and end<=value['breaks'][index-1] for index,end in enumerate(value['breaks']))):
        raise ValueError('无效的文字分组参数')
    return {'revision':value['revision'],'breaks':list(value['breaks'])}


def prepare_list_update(snapshot,params,proof=False,*,migrate_legacy=False):
    if '_scoped_list' in params:
        current=snapshot.get('list_paragraphs')
        if current is None or not snapshot.get('scoped_list_supported'):
            raise ValueError('当前 Photoshop 图层无法核对局部列表缩进')
        params=dict(params)
        xml,changed,enabled=params.pop('_scoped_list')
        layout,xml=text_list.formatting(params['value'],params['origins'],current,xml,enabled,changed=changed)
        return {**params,'list_layout':layout,'list_xmp':xml}
    model=snapshot.get('object_source')
    legacy=migrate_legacy and model and (model['schema']==2 or text_list.legacy_vector(model))
    if legacy and 'cells' not in params and 'list_options' not in params and not proof:
        # list-v1 computed hanging indents in its PDF, outside the descriptor.
        # Measure the saved list on the explicit update that migrates it.
        options=text_list.read(model['layer']['xmp'])
        if options is not None:
            if 'find' in params:
                original=model['layer']['text']['textKey']
                replacement=compute(original,{'revision':params['revision'],'draft':original,'operation':'replace',
                    'regex':False,'ignore_case':False,'find':params['find'],'replacement':params['replacement']})
                params={key:value for key,value in params.items() if key not in ('find','replacement')}
                params.update({key:replacement[key] for key in ('value','origins','count')})
            params={**params,'list_options':options}
    if 'list_options' in params:
        if 'list_xmp' not in snapshot:raise ValueError('列表保存需要正常重启PS加载UXP0.3.81')
        enabled=params['list_options'] is not None
        xml=text_list.write(snapshot['list_xmp'],params['list_options'])
        if not model or model['schema']==1 and not text_list.legacy_vector(model) or legacy:
            current=snapshot.get('list_paragraphs')
            if current is None and model:
                rows=model['layer']['text']['paragraphStyleRange']
                base=rows[0]['paragraphStyle'].get('baseParentStyle',{})
                def points(value):
                    if value==0:return 0
                    return value['_value']*(72/model['canvas']['resolution'] if value['_unit']=='pixelsUnit' else 1)
                current=[]
                for row in rows:
                    style=row['paragraphStyle'];inherited={**base,**style.get('baseParentStyle',{}),**style}
                    current.append({'from':row['from'],'to':row['to'],'start':points(inherited.get('startIndent',0)),
                                    'first':points(inherited.get('firstLineIndent',0))})
            if current is None:raise ValueError('请重新读取支持列表排版的图层')
            formatting,xml=text_list.formatting(params['value'],params['origins'],current,xml,enabled)
            params={**params,'list_layout':formatting}
        params={**{key:value for key,value in params.items() if key!='list_options'},'list_xmp':xml}
    return params


class TextTools:
    def __init__(self,app):
        self.app=app
        self.snapshot=None
        self.reading=False
        self.plan=None
        self.transient_plan=None
        self.proved=None
        self.table_layout_plan=self.table_layout_request=None
        self.progress=None

    def available(self):
        require_available(self.app)

    async def read(self,args,*,fast=False,trace=None,table_only=False,new_text=False,new_text_style=None):
        self.available()
        if self.reading:raise RuntimeError('文字读取进行中，请等待结果')
        self.reading=True;self.snapshot=None;self.plan=None;self.proved=None
        self.table_layout_plan=self.table_layout_request=None
        try:
            defaults=typeset_settings.new_text_style(new_text_style) if new_text and new_text_style is not None else {}
            result=await asyncio.to_thread(self.app.bridge.transport.call,'inspect',text_inspect=True,
                                           **({'new_text_style':defaults} if defaults else {}),
                                           **({'read_trace':trace} if trace else {}),
                                           **({'table_only':True} if table_only else {}),
                                           **({'new_text':True} if new_text else {}),
                                           **({'text_fast':True} if fast else {}))
            snapshot=result.get('text')
            if new_text and (not isinstance(snapshot,dict) or snapshot.get('new_text') is not True):raise RuntimeError('请更新 Photoshop 文字组件')
            if table_only and (not isinstance(snapshot,dict) or snapshot.get('table_only') is not True):raise RuntimeError('请更新 Photoshop 表格组件')
            if isinstance(snapshot,dict) and 'object_xmp' in snapshot:
                model=text_object.read(snapshot['object_xmp'])
                table={'text':'','table':model['table'],'table_canvas':[model['canvas'][key] for key in ('width','height','resolution')],
                       'table_align':model.get('align','left'),'table_style':model.get('style',{}),
                       'typography_supported':False} if model['schema']==3 else None
                snapshot={**snapshot,**(table if table is not None else {'text':model['layer']['text']['textKey'],'list_xmp':model['layer']['xmp']}),'object_source':model,'object_render':text_object.render_hash(snapshot['object_xmp']),'vector_object':True}
                raw=model.get('layer',{}).get('text',{})
                shapes=raw.get('textShape',[])
                matrix=raw.get('transform',{})
                snapshot['object_split_supported']=(snapshot.get('object_split_supported') is True and
                    model['schema']==1 and not text_list.legacy_vector(model) and not raw.get('kerningRange') and len(shapes)==1 and
                    shapes[0].get('char',{}).get('_value') in ('paint','box') and
                    shapes[0].get('rowCount',1)==shapes[0].get('columnCount',1)==1 and
                    raw.get('orientation',{}).get('_value')=='horizontal' and
                    raw.get('warp',{}).get('warpStyle',{}).get('_value')=='warpNone' and
                    all(abs(matrix.get(k,v)-v)<.00001 for k,v in (('xx',1),('yy',1),('xy',0),('yx',0))))
                canvas=model['canvas']
                conversion=snapshot.pop('plain_conversion',None)
                if (snapshot['object_split_supported'] and snapshot.get('table_document')==[canvas[k] for k in ('width','height','resolution')]
                        and snapshot.get('table_color_profile')==canvas['profile'] and isinstance(conversion,dict)
                        and type(conversion.get('history')) is int and isinstance(conversion.get('losses'),list)
                        and all(isinstance(loss,str) and len(loss)<=120 for loss in conversion['losses'])):
                    snapshot['plain_conversion']=conversion
                eligible=(snapshot.get('object_proof') is True and model['schema'] in (1,3) and not text_list.legacy_vector(model) and canvas['profile']=='sRGB IEC61966-2.1'
                          and snapshot.get('proof_resolution')==canvas['resolution']
                          and (model['schema']!=1 or snapshot.get('proof_size')==[canvas['width'],canvas['height']]))
                snapshot.update(object_proof=eligible,proof_available=eligible,proof_encoding='png',
                                isolated_proof=eligible and snapshot.get('isolated_proof') is True)
            multi=isinstance(snapshot,dict) and snapshot.get('multi_text') is True
            if (not isinstance(snapshot,dict) or not isinstance(snapshot.get('text'),str) or len(snapshot['text'])>20000 or
                    not isinstance(snapshot.get('revision'),str) or not 1<=len(snapshot['revision'])<=128 or
                    not isinstance(snapshot.get('name'),str) or len(snapshot['name'])>2000):
                raise RuntimeError('文字读取结果不完整')
            target=validate_target(snapshot.get('target'))
            if multi:
                layers=snapshot.get('layers')
                if (not 2<=len(target['layer_ids'])<=64 or snapshot['target'].get('session')!=result.get('session') or
                        not isinstance(layers,list) or len(layers)!=len(target['layer_ids']) or
                        {item.get('layer_id') for item in layers if isinstance(item,dict)}!=set(target['layer_ids'])):
                    raise RuntimeError('多选文字读取会话不一致')
                public_layers=[]
                layer_summaries=[]
                for item in layers:
                    if (not isinstance(item,dict) or not isinstance(item.get('text'),str) or len(item['text'])>20000 or
                            not isinstance(item.get('name'),str) or not isinstance(item.get('style_source'),dict)):
                        raise RuntimeError('多选文字图层数据不完整')
                    res=item.get('resolution',snapshot.get('resolution',72))
                    ranges=style_ranges(item['style_source'],res)
                    summary=summarize_ranges(ranges)
                    layer_summaries.append(summary)
                    public_layers.append({
                        'layer_id':item['layer_id'],
                        'name':item['name'],
                        'text':item['text'],
                        'resolution':res,
                        'paragraph_alignment_supported':bool(item.get('paragraph_alignment_supported')),
                        'paragraph_indents_supported':bool(item.get('paragraph_indents_supported')),
                        'styles':summary,
                        'style_ranges':ranges,
                    })
                self.snapshot=snapshot
                public={key:value for key,value in snapshot.items() if key not in ('layers','style_source')}
                public['layers']=public_layers
                agg={}
                if layer_summaries:
                    for key,first in layer_summaries[0].items():
                        agg[key]=first if all(s.get(key)==first for s in layer_summaries[1:]) else '混合'
                public['styles']=agg
                return {**public,'message':f'已读取 {len(public_layers)} 个文字图层；预览不会修改PS'}
            if len(target['layer_ids'])!=1 or snapshot['target'].get('session')!=result.get('session'):
                raise RuntimeError('文字读取会话不一致')
            if snapshot.get('proof_available') and snapshot.get('proof_encoding')!='png':
                snapshot['proof_available']=False
            self.snapshot=snapshot
            public={key:value for key,value in snapshot.items() if key not in ('style_source','list_xmp','list_paragraphs','object_xmp','object_source','object_render','object_frame')}
            if table_only or 'table' in snapshot:
                model=snapshot.get('object_source')
                profile=model['canvas']['profile'] if model else snapshot.get('table_color_profile')
                if profile=='sRGB IEC61966-2.1':public['table_native_drawing']=True
            if 'table' in snapshot:
                document=snapshot.get('object_canvas_size')
                bounds=axis_aligned_object_bounds(snapshot.get('object_frame'),document)
                if bounds:
                    box=[value/document[index%2] for index,value in enumerate(bounds)]
                    if text_canvas.valid_box(box):public['table_frame']=box
            if snapshot.get('typography_supported'):
                model=snapshot.get('object_source')
                if model and (model['schema']==2 or text_list.legacy_vector(model)):
                    public['typography_supported']=snapshot['typography_supported']=False
                else:
                    raw=model['layer']['text'] if model else snapshot['style_source']
                    ranges=style_ranges(raw,model['canvas']['resolution'] if model else snapshot['resolution'])
                    if model and model['schema']==1:
                        shapes=raw.get('textShape',[])
                        supported=(len(shapes)==1 and raw.get('orientation',{}).get('_value')=='horizontal'
                                   and raw.get('warp',{}).get('warpStyle',{}).get('_value')=='warpNone'
                                   and shapes[0].get('char',{}).get('_value') in ('paint','box')
                                   and shapes[0].get('columnCount',1)==shapes[0].get('rowCount',1)==1)
                        public['paragraph_indents_supported']=snapshot['paragraph_indents_supported']=(
                            supported and shapes[0]['char']['_value']=='box')
                        public['paragraph_alignment_supported']=snapshot['paragraph_alignment_supported']=raw.get('orientation',{}).get('_value')=='horizontal'
                        if supported:
                            geometry=object_text_geometry(raw,model['canvas'],snapshot.get('object_frame'),
                                snapshot.get('object_canvas_size',snapshot.get('proof_size')),ranges['textStyle'][0]['values'],
                                text_object.render_bounds(snapshot['object_xmp'],model['canvas']))
                            if geometry:
                                size,public['object_text_frame']=geometry
                                if size and snapshot.get('box_resize_available'):public['box_size']=snapshot['box_size']=size
                    public['styles']=summarize_ranges(ranges)
                    resolution=model['canvas']['resolution'] if model else snapshot.get('resolution')
                    transform_scale=1.0
                    raw_transform=raw.get('transform') if isinstance(raw,dict) else None
                    if isinstance(raw_transform,dict):
                        xx=raw_transform.get('xx',1);yy=raw_transform.get('yy',1)
                        xy=raw_transform.get('xy',0);yx=raw_transform.get('yx',0)
                        if (all(type(v) in (int,float) and math.isfinite(v) for v in (xx,yy,xy,yx))
                                and abs(xy)<1e-5 and abs(yx)<1e-5 and abs(xx-yy)<1e-4 and xx>0.01):
                            transform_scale=float(xx)
                    doc_px_per_pt=(float(resolution)/72.0)*transform_scale if (type(resolution) in (int,float) and math.isfinite(resolution) and resolution>0) else 0.0
                    if math.isfinite(doc_px_per_pt) and doc_px_per_pt>0:
                        public['doc_px_per_pt']=doc_px_per_pt
                    auto_leading_ratio=0.0
                    para_runs=raw.get('paragraphStyleRange') if isinstance(raw,dict) else None
                    if isinstance(para_runs,list) and para_runs:
                        first_ps=para_runs[0].get('paragraphStyle') if isinstance(para_runs[0],dict) else None
                        root_para=first_ps.get('baseParentStyle') if isinstance(first_ps,dict) and isinstance(first_ps.get('baseParentStyle'),dict) else {}
                        for pr in para_runs:
                            ps=pr.get('paragraphStyle') if isinstance(pr,dict) else None
                            if not isinstance(ps,dict):continue
                            chain=[ps]
                            while isinstance(chain[-1].get('baseParentStyle'),dict):chain.append(chain[-1]['baseParentStyle'])
                            chain.append(root_para)
                            val=next((s['autoLeadingPercentage'] for s in chain if 'autoLeadingPercentage' in s),None)
                            if type(val) in (int,float) and math.isfinite(val) and val>0:
                                ratio=float(val)/100.0 if val>10 else float(val)
                                if 0.5<=ratio<=5.0:
                                    auto_leading_ratio=ratio
                                    break
                    if auto_leading_ratio>0:
                        public['auto_leading_ratio']=auto_leading_ratio
                    if public.get('box_size') and doc_px_per_pt>0:
                        em=0.0
                        for entry in ranges.get('textStyle',[]):
                            try:
                                candidate=float(entry['values']['size'])*doc_px_per_pt
                            except (ValueError, TypeError, KeyError):
                                continue
                            if math.isfinite(candidate) and candidate>0:
                                em=candidate
                                break
                        if math.isfinite(em) and em>0:
                            public['box_font_pixels']=em
                    if snapshot.get('typography_runs_supported'):public['style_ranges']=ranges
                    if snapshot.get('opentype_supported'):
                        fallback=raw['textStyleRange'][0]['textStyle'].get('baseParentStyle')
                        public['font_runs']=[[run['from'],run['to'],font_in_run(run['textStyle'],fallback)]
                                             for run in raw['textStyleRange']]
                    if snapshot.get('kerning_supported'):
                        if model:
                            shapes=raw.get('textShape',[])
                            public['kerning_supported']=snapshot['kerning_supported']=(model['schema']==1 and len(shapes)==1
                                and shapes[0].get('char',{}).get('_value') in ('paint','box')
                                and raw.get('orientation',{}).get('_value')=='horizontal'
                                and raw.get('warp',{}).get('warpStyle',{}).get('_value')=='warpNone')
                        public['kerning_pairs']=[[row['to'],row['kerning']] for row in raw.get('kerningRange',[])
                                                 if isinstance(row,dict) and type(row.get('to')) is int and type(row.get('kerning')) is int]
            if 'list_xmp' in snapshot:
                try:
                    xml=snapshot['list_xmp']
                    public['list_options']=text_list.read(xml)
                    records=text_list.scopes(xml,snapshot['text']) if 'scopes' in xml else None
                    if records:
                        public['scoped_list_saved']=True
                        public['scoped_list_options']=next(iter(records.values()))['options']
                    public['scoped_list_supported']=snapshot.get('scoped_list_supported') is True and public['list_options'] is None
                except ValueError as error:
                    public['scoped_list_supported']=False
                    public['list_warning']=str(error)
            return {**public,'message':'文字已读取；预览不会修改PS'}
        finally:self.reading=False

    async def replace(self,args):
        return await self._apply(replace_parameters(args),'text.replace')

    async def split(self,args,menu_guard=None):
        return await self._apply(split_parameters(args),'text.split',menu_guard)

    async def write(self,args,menu_guard=None):
        if not isinstance(args,dict) or set(args) not in ({'revision','draft'},{'revision','draft','list_options'}):raise ValueError('无效的文字写回参数')
        result=await self.preview({**args,'operation':'edit'})
        return await self.apply({'revision':args['revision'],'plan_id':result['plan_id']},menu_guard)

    async def multi_apply(self,args,menu_guard=None):
        self.available()
        snapshot=self.snapshot
        if (not isinstance(args,dict) or set(args)!={'revision','edits'} or
                not snapshot or snapshot.get('multi_text') is not True or args['revision']!=snapshot['revision']):
            raise ValueError('多选文字读取已过期，请重新读取')
        edits=args['edits']
        if not isinstance(edits,list) or not 1<=len(edits)<=64:
            raise ValueError('请提供 1 至 64 项批量文字修改')
        by_id={item['layer_id']:item for item in snapshot['layers']}
        seen=set()
        prepared=[]
        for entry in edits:
            if not isinstance(entry,dict) or not {'layer_id','draft'}<=set(entry)<={'layer_id','draft','typography_runs'}:
                raise ValueError('批量文字修改条目无效')
            layer_id=entry['layer_id']
            if type(layer_id) is not int or layer_id not in by_id or layer_id in seen:
                raise ValueError('批量文字目标图层无效')
            seen.add(layer_id)
            layer=by_id[layer_id]
            draft=entry['draft']
            if not isinstance(draft,str) or units(draft)>20000 or '\0' in draft or not normalize(draft):
                raise ValueError('文字内容不能为空，且上限为 20000 字符')
            plan=compute(layer['text'],{'revision':snapshot['revision'],'draft':draft,'operation':'edit'})
            styles=[]
            if 'typography_runs' in entry and entry['typography_runs']:
                styles=typography_runs(entry['typography_runs'])
                layer_caps={
                    **snapshot,
                    'paragraph_alignment_supported':bool(layer.get('paragraph_alignment_supported')),
                    'paragraph_indents_supported':bool(layer.get('paragraph_indents_supported')),
                    'list_xmp':'',
                }
                for style in styles:
                    validate_style_scope(style,layer_caps,{'operation':'edit'})
                styles=map_typography(styles,normalize(draft),plan.get('draft_origins'))
            if plan['value']==layer['text'] and not styles:
                continue
            item={
                'layer_id':layer_id,
                'revision':snapshot['revision'],
                'value':plan['value'],
                'origins':plan['origins'],
                'count':plan['count'],
            }
            if styles:item['typography_runs']=styles
            prepared.append(item)
        if not prepared:
            return {'verified':True,'count':0,'message':'没有需要写回的文字改动'}
        app=self.app
        async with app.operation_lock:
            await app.broadcast({'type':'operation','busy':True,'action':'text.replace'})
            try:
                if menu_guard:
                    await menu_guard()
                    await asyncio.to_thread(app.desktop.focus_search_result,keep_menu=True)
                else:
                    await asyncio.to_thread(app.desktop.focus_search_result)
                result=await app.bridge.execute_text(
                    snapshot['target'],
                    {'revision':snapshot['revision'],'multi_edits':prepared},
                    'text.replace',
                    before_dispatch=menu_guard,
                )
                self.snapshot=None;self.plan=None;self.table_layout_plan=self.table_layout_request=None
                app.desktop.layer_context=dict(app.bridge.layer_context)
                return result
            finally:
                await app.broadcast({'type':'operation','busy':app.bridge.busy})

    def _table_parameters(self,args, *, extra=()):
        allowed={'revision','cells','position','layout','style',*extra}
        if not isinstance(args,dict) or not {'revision','cells'}<=set(args)<=allowed:
            raise ValueError('表格参数无效')
        params={'revision':args['revision'],'cells':text_object.table_cells(args['cells'])}
        if 'position' in args:
            if self.snapshot and 'table' in self.snapshot:raise ValueError('已有表格的位置由 Photoshop 图层控制')
            params['position']=text_object.table_position(args['position'])
        if 'layout' in args:params['layout']=text_object.table_layout(args['layout'])
        if 'style' in args:params['style']=text_object.table_style(args['style'],len(params['cells'][0]),rows=len(params['cells']))
        return params

    @staticmethod
    def _table_layout_model(snapshot,params):
        layout=params.get('layout',{})
        if not {'width','height'}<=layout.keys() or params.get('style',{}).get('wrap') is not True:
            raise ValueError('自动换行预览需要明确的表格宽高')
        existing=snapshot.get('object_source')
        if existing and existing.get('schema')==3:
            canvas=existing['canvas'].copy()
            align=layout.get('align',existing.get('align','left'))
        else:
            document=snapshot.get('table_document')
            profile=snapshot.get('table_color_profile')
            if (snapshot.get('new_text') or snapshot.get('vector_object') or not isinstance(document,list) or
                    len(document)!=3 or any(type(value) not in (int,float) or not 0<value<=30000 for value in document) or
                    not isinstance(profile,str)):
                raise ValueError('当前画布缺少已核对的表格信息')
            width,height,resolution=document
            if layout['width']>width or layout['height']>height:
                raise ValueError('表格宽高超过 Photoshop 画布')
            canvas={'resolution':resolution,'mode':'RGB','depth':8,'profile':profile}
            align=layout.get('align','left')
        canvas.update(width=layout['width'],height=layout['height'])
        model={'schema':3,'canvas':canvas,'table':params['cells'],'style':params['style']}
        if align!='left':model['align']=align
        return model

    async def table_layout(self,args):
        from .table_pdf import prepare_wrap
        self.available()
        ticket=object()
        self.table_layout_request=ticket
        self.table_layout_plan=None
        params=self._table_parameters(args,extra=('preview_renderer',))
        renderer=args.get('preview_renderer')
        if renderer is not None and renderer!='direct2d':
            raise ValueError('表格预览绘制方式不受支持')
        snapshot=self.snapshot
        if not snapshot or params['revision']!=snapshot['revision']:
            raise ValueError('表格读取已过期，请重新读取')
        model=self._table_layout_model(snapshot,params)
        if renderer=='direct2d' and model['canvas']['profile']!='sRGB IEC61966-2.1':
            raise ValueError('原生表格换行预览需要 sRGB 文档')
        compiled=await asyncio.to_thread(prepare_wrap,model)
        if self.snapshot is not snapshot or self.table_layout_request is not ticket:
            raise ValueError('表格读取已改变，请重新预览')
        value=compiled.preview(renderer=renderer)
        identity=secrets.token_hex(16)
        self.table_layout_plan=(identity,snapshot,self.table_proof_key(params),compiled)
        return {'layout_id':identity,'revision':params['revision'],'layout':value}

    async def table(self,args,menu_guard=None):
        params=self._table_parameters(args,extra=('plan_id','layout_id'))
        style=params.get('style',(self.snapshot or {}).get('table_style',{}))
        compiled=None
        if 'layout_id' in args or style.get('wrap') is True:
            preview=self.table_layout_plan
            if ('plan_id' in args or style.get('wrap') is not True or not preview or
                    args.get('layout_id')!=preview[0] or self.snapshot is not preview[1] or
                    self.table_proof_key(params)!=preview[2]):
                raise ValueError('表格自动换行草稿已改变，请先确认最新预览')
            compiled=preview[3]
            self.table_layout_plan=None
        if 'plan_id' in args:
            if (not self.plan or self.plan[2]!='text.replace' or self.plan[0]==self.transient_plan or
                    (self.plan[0],self.plan[1]['revision'])!=(args['plan_id'],args['revision'])):
                raise ValueError('文字预览已改变，请等待最新预览')
            if not self.snapshot or self.snapshot.get('vector_object'):raise ValueError('文字和表格一起应用需要普通可编辑文字层')
            params.update(self.plan[1]);self.plan=None
        key=self.table_proof_key(params)
        return await self._apply(params,'text.object',menu_guard,
                                 proof_history=self.proved[1] if self.proved and self.proved[0]==key else None,
                                 **({'table_layout':compiled} if compiled is not None else {}))

    @staticmethod
    def table_proof_key(params):
        return (params['revision'],tuple(tuple(row) for row in params['cells']),
                tuple(params.get('position',())),tuple(sorted(params.get('layout',{}).items())),
                json.dumps(params.get('style',{}),sort_keys=True))
    async def vector(self,args,menu_guard=None):
        conversion=None
        if isinstance(args,dict) and 'plain_conversion' in args:
            args=dict(args)
            conversion=args.pop('plain_conversion')
            saved=self.snapshot or {}
            if (set(args)!={'revision','plan_id'} or not saved.get('vector_object') or
                    not isinstance(conversion,dict) or conversion!=saved.get('plain_conversion')):
                raise ValueError('转换目标或效果已变化，请重新读取并确认')
        history=None
        position=None
        if isinstance(args,dict) and 'position' in args:
            if not self.snapshot or not self.snapshot.get('new_text'):raise ValueError('当前文字位置由图层控制')
            args=dict(args)
            position=text_object.table_position(args.pop('position'))
        if isinstance(args,dict) and set(args)=={'revision','plan_id'}:
            if not self.plan or args['plan_id']==self.transient_plan or (args['plan_id'],args['revision'])!=(self.plan[0],self.plan[1]['revision']) or self.plan[2]!='text.replace':raise ValueError('文字对象预览已改变，请先选定字体')
            identity,params,_=self.plan;self.plan=None
            if self.proved and self.proved[0]==identity:history=self.proved[1]
        else:
            if not isinstance(args,dict) or set(args) not in ({'revision','draft'},{'revision','draft','list_options'}):raise ValueError('文字对象草稿无效')
            result=await self.preview({**args,'operation':'edit'});_,params,_=self.plan;self.plan=None
        if position is not None:params={**params,'position':position}
        if conversion is not None:params={**params,'plain_conversion':conversion}
        return await self._apply(params,'text.object',menu_guard,proof_history=history)

    async def find(self,args):
        self.available()
        snapshot=self.snapshot
        args=parameters({**args,'operation':'find-change' if 'replacement' in args else 'find'})
        if not snapshot or args['revision']!=snapshot['revision']:raise ValueError('文字读取已过期，请重新读取')
        xml=snapshot.get('list_xmp','')
        if args['operation']=='find-change' and 'scopes' in xml and text_list.scopes(xml,snapshot['text']):
            raise ValueError('请使用选区列表操作并保留正文段落')
        result=await asyncio.to_thread(evaluate,snapshot['text'],args)
        if self.snapshot is not snapshot:raise ValueError('文字读取已改变，请重新查找')
        return result

    async def preview(self,args):
        self.available();saved=self.snapshot;self.plan=None
        scoped=isinstance(args,dict) and 'list_range' in args
        selection=None
        if scoped:
            args=dict(args)
            selection=args.pop('list_range')
        style_target=saved
        shape=None
        if isinstance(args,dict) and 'text_kind' in args:
            shape=args['text_kind'];captured=(saved or {}).get('native_text_shape')
            if (not isinstance(captured,dict) or captured.get('kind') not in ('paint','box') or
                    shape not in ('paint','box') or shape==captured['kind'] or args.get('operation')!='edit' or
                    saved.get('vector_object') or 'list_options' in args or 'box_shift_x' in args or
                    text_list.read(saved.get('list_xmp','')) is not None or
                    'scopes' in saved.get('list_xmp','') and text_list.scopes(saved['list_xmp'],saved.get('text')) or
                    (shape=='box')!=('box_size' in args)):
                raise ValueError('请从普通水平文字读取当前形态后转换')
            style_target={**saved,'box_size':box_dimensions(args['box_size']) if shape=='box' else None,
                          'paragraph_indents_supported':shape=='box'}
            args={key:value for key,value in args.items() if key!='text_kind'}
        if saved and saved.get('new_text') and isinstance(args,dict) and 'box_size' in args:
            # The new frame lives in the draft. Keep the saved point-text snapshot immutable.
            style_target={**saved,'box_size':box_dimensions(args['box_size']),'paragraph_indents_supported':True}
        transient=False
        styles=None
        style_key=None
        if isinstance(args,dict) and ('typography' in args or 'typography_runs' in args):
            if not saved or not saved.get('typography_supported'):
                raise ValueError('请重新读取支持排版的文字层或矢量文字对象')
            if args.get('operation')=='split' and not saved.get('split_typography_supported'):
                raise ValueError('请更新执行插件并重新读取支持带样式拆分的文字层')
            if 'typography_runs' in args:
                if 'typography' in args or not saved.get('typography_runs_supported'):
                    raise ValueError('多范围样式需要更新执行插件并重新读取文本')
                style_key='typography_runs'
                styles=typography_runs(args[style_key])
            else:
                style_key='typography'
                styles=[typography(args[style_key])]
            for style in styles:validate_style_scope(style,style_target,args)
            args={key:value for key,value in args.items() if key!=style_key}
        if isinstance(args,dict) and 'font_preview' in args:
            if (args['font_preview'] is not True or not saved or not saved.get('proof_available') or args.get('operation')!='edit' or
                    not styles or not any('fontPostScriptName' in style for style in styles)):
                raise ValueError('字体预览参数无效')
            transient=True
            args={k:v for k,v in args.items() if k!='font_preview'}
        kern=None
        box=None
        shift=None
        if isinstance(args,dict) and 'box_size' in args:
            if not style_target or not style_target.get('box_size') or args.get('operation')=='split':raise ValueError('当前文字框无法调整尺寸')
            box=box_dimensions(args['box_size'])
            if 'box_shift_x' in args:
                if not saved.get('box_shift_supported'):raise ValueError('当前文字框无法移动左边缘')
                shift=box_horizontal_shift(args['box_shift_x'])
            args={key:value for key,value in args.items() if key not in ('box_size','box_shift_x')}
        if isinstance(args,dict) and 'kerning' in args:
            if not saved or not saved.get('kerning_supported') or args.get('operation')!='edit':
                raise ValueError('手动字偶微调需要打开支持的水平文字并选择编辑')
            kern=kerning_edits(args['kerning'])
            args={key:value for key,value in args.items() if key!='kerning'}
        carried=isinstance(args,dict) and 'list_options' in args
        if carried and args.get('operation') in ('list','split'):raise ValueError('列表草稿参数无效')
        params=parameters({key:value for key,value in args.items() if key!='list_options'} if carried else args)
        if params['operation'] in ('find','find-change'):raise ValueError('请通过查找入口读取匹配位置')
        if not saved or params['revision']!=saved['revision']:raise ValueError('文字读取已过期，请重新读取')
        xml=saved.get('list_xmp','')
        existing_scopes=text_list.scopes(xml,saved['text']) if 'scopes' in xml else None
        scope_update=None
        if scoped:
            if (params['operation']!='list' or not saved.get('scoped_list_supported') or
                    saved.get('vector_object') or saved.get('new_text') or
                    styles or kern or box or carried):
                raise ValueError('请先确认其他草稿，局部列表仅支持普通水平文字层')
            result,updated,changed,enabled=text_list.scoped_plan(saved['text'],params,selection,xml)
            scope_update=(updated,changed,enabled)
        elif existing_scopes and (params['operation']!='edit' or normalize(params['draft'])!=normalize(saved['text']) or carried):
            raise ValueError('当前图层包含局部列表，请使用选区列表操作并保留正文段落')
        # Style-only drafts have identity origins and never need the diff worker.
        elif (params['operation']=='edit' or params['operation']=='split' and params['mode'] in ('lines','literal')) and normalize(params['draft'])==normalize(saved['text']):
            result=compute(saved['text'],params)
        else:result=await asyncio.to_thread(evaluate,saved['text'],params)
        if self.snapshot is not saved:raise ValueError('文字读取已改变，请重新预览')
        split=result['kind']=='split'
        payload={key:result[key] for key in ({'value','origins','count','breaks','layout'} if split else {'value','origins','count'})}
        draft_origins=result.get('draft_origins')
        if styles:styles=map_typography(styles,normalize(params['draft']),draft_origins)
        if styles:payload[style_key]=styles if style_key=='typography_runs' else styles[0]
        if kern:payload['kerning']=kern
        if box:payload['box_size']=box
        if shift is not None:payload['box_shift_x']=shift
        if shape:payload['text_kind']=shape
        payload['revision']=saved['revision'];payload=mapped_parameters(payload,split)
        changed_list=None
        if not split and not carried and params['operation']!='list' and result['value']!=saved['text'] and 'list_xmp' in saved:
            changed_list=text_list.read(saved['list_xmp'])
        if scope_update is not None:
            payload['_scoped_list']=scope_update
        elif params['operation']=='list' or carried:
            value=args['list_options'] if carried else (None if params['kind']=='remove' else {key:params[key] for key in text_list.KEYS})
            value=text_list.options(value)
            if 'list_xmp' not in saved:raise ValueError('列表保存需要正常重启PS加载UXP0.3.81')
            text_list.write(saved['list_xmp'],value)
            payload['list_options']=value
        elif changed_list is not None:
            payload['list_options']=changed_list
        identity=secrets.token_hex(16);self.plan=(identity,payload,'text.split' if split else 'text.replace')
        self.transient_plan=identity if transient else None
        response={key:result[key] for key in ('preview','value','count','changed','kind','characters','matches')}|{'plan_id':identity}
        if split:response['group_ranges']=result['group_ranges']
        if draft_origins is not None:response['draft_origins']=draft_origins
        return response

    async def proof(self,args,menu_guard):
        saved=self.snapshot
        if not isinstance(args,dict) or not saved or args.get('revision')!=saved['revision']:
            raise ValueError('请重新读取画布草稿')
        table='cells' in args
        vector=args.get('vector',False)
        if type(vector) is not bool or vector and (table or not saved.get('object_proof')):
            raise ValueError('当前文档尚不支持矢量草稿预览')
        isolated=args.get('isolated',False)
        if type(isolated) is not bool or (isolated and saved.get('isolated_proof') is not True):
            raise ValueError('当前文档尚不支持独立背景预览')
        if table:
            if set(args)-{'revision','cells','scale','isolated','layout','style'} or not saved.get('object_proof'):
                raise ValueError('当前文档尚不支持表格草稿预览')
            params={'revision':saved['revision'],'cells':text_object.table_cells(args['cells'])}
            if 'layout' in args:params['layout']=text_object.table_layout(args['layout'])
            if 'style' in args:params['style']=text_object.table_style(args['style'],len(params['cells'][0]),rows=len(params['cells']))
            key=self.table_proof_key(params)
        else:
            if (set(args)-{'revision','plan_id','scale','isolated','vector'} or not self.plan or args.get('plan_id')!=self.plan[0]
                    or saved['revision']!=self.plan[1]['revision'] or self.plan[2]!='text.replace' or not saved.get('proof_available')):
                raise ValueError('请重新生成当前排版草稿')
            key,params,_=self.plan
        scale=args.get('scale',1)
        size=self.snapshot.get('proof_size')
        if type(scale) is not int or not 1<=scale<=8 or (scale>1 and
                (not isinstance(size,list) or len(size)!=2 or any(type(i) is not int or not 1<=i*scale<=8192 for i in size)
                 or size[0]*size[1]*scale**2>16777216)):
            raise ValueError('草稿预览分辨率超出范围')
        if scale>1 and (not self.proved or self.proved[0]!=key):
            raise ValueError('请先获取当前草稿的原尺寸预览')
        result=await self._apply(params,'text.proof',menu_guard,proof_history=self.proved[1] if scale>1 else None,proof_scale=scale,vector_proof=vector,
                                 **({'proof_isolated':True} if isolated else {}))
        memory,frame=result['frame']
        if self.snapshot is not saved or (not table and (not self.plan or self.plan[0]!=key)):
            memory.close()
            raise ValueError('草稿已改变，请重新预览')
        if scale==1:self.proved=(key,frame['history'])
        return memory,{**frame,**({'table':True} if table else {'plan_id':key})}

    async def apply(self,args,menu_guard=None):
        position=None
        if isinstance(args,dict) and 'position' in args:
            snapshot=self.snapshot or {}
            if (not snapshot.get('new_text') or snapshot.get('plain_text_create') is not True or
                    not self.plan or self.plan[2]!='text.replace'):
                raise ValueError('当前文字位置由图层控制')
            args=dict(args);position=text_object.table_position(args.pop('position'))
        if not isinstance(args,dict) or set(args)!={'revision','plan_id'} or not self.plan or args['plan_id']==self.transient_plan or (args['plan_id'],args['revision'])!=(self.plan[0],self.plan[1]['revision']):
            raise ValueError('预览已改变，请重新计算后确认')
        identity,params,command=self.plan;self.plan=None
        if position is not None:params={**params,'position':position}
        proof=self.proved;self.proved=None
        return await self._apply(params,command,menu_guard,proof[1] if proof and proof[0]==identity else None)

    async def _apply(self,params,command,menu_guard=None,proof_history=None,proof_scale=1,proof_isolated=False,vector_proof=False,table_layout=None):
        self.available()
        snapshot=self.snapshot
        if not snapshot or params['revision']!=snapshot['revision']:raise ValueError('文本预览已过期，请重新读取')
        if snapshot.get('table_only') and (command!='text.object' or 'cells' not in params or 'origins' in params):raise ValueError('独立表格只支持创建智能对象')
        if 'table' in snapshot and 'cells' not in params:raise ValueError('请在表格页修改单元格')
        proof=command=='text.proof'
        if not proof:self.table_layout_plan=self.table_layout_request=None
        object_operation=command=='text.object' or vector_proof or snapshot.get('vector_object') or 'cells' in params
        local=params.get('_scoped_list')
        xml=snapshot.get('list_xmp','')
        if local and (object_operation or command not in ('text.replace','text.proof')):
            raise ValueError('局部列表只支持普通水平文字层')
        if not local and 'scopes' in xml and text_list.scopes(xml,snapshot['text']) and (
                object_operation or command=='text.split' or 'find' in params or 'text_kind' in params or
                params.get('value',snapshot['text'])!=snapshot['text'] or 'list_options' in params):
            raise ValueError('当前图层包含局部列表，请保留正文段落并使用选区列表操作')
        if snapshot.get('new_text'):
            plain=command=='text.replace' and snapshot.get('plain_text_create') is True and 'position' in params
            if (command!='text.object' and not plain) or 'cells' in params or 'list_options' in params:
                raise ValueError('请先置入新文字，再调整列表或插入表格')
            params={**params,'new_text':True}
        if snapshot.get('vector_object'):
            if command=='text.split' and not snapshot.get('object_split_supported'):raise ValueError('当前对象的文字排版尚不能核对拆分位置')
            params={**params,'object_source':snapshot['object_source'],'object_render':snapshot['object_render']}
        params=prepare_list_update(snapshot,params,proof)
        if 'cells' in params and 'origins' in params:
            table_keys={'revision','cells','position','layout','style'}
            edit={key:value for key,value in params.items() if key not in table_keys or key=='revision'}
            params={key:value for key,value in params.items() if key in table_keys}
            params['text_edit']=edit
        app=self.app
        async with app.operation_lock:
            await app.broadcast({'type':'operation','busy':True,'action':'text.object' if object_operation and not proof else command})
            try:
                if menu_guard:
                    await menu_guard()
                    if command!='text.proof':await asyncio.to_thread(app.desktop.focus_search_result,keep_menu=True)
                else:await asyncio.to_thread(app.desktop.focus_search_result)
                if object_operation:result=await app.bridge.execute_text_object(snapshot['target'],params,
                    **({'progress':self.progress} if self.progress and not proof else {}),
                    **({'table_layout':table_layout} if table_layout is not None else {}),
                    **({'before_dispatch':menu_guard} if menu_guard else {}),
                    **({'proof_scale':proof_scale} if proof else {}),
                    **({'proof_isolated':True} if proof_isolated else {}),
                    **({'proof_history':proof_history} if proof_history is not None else {}))
                else:result=await app.bridge.execute_text(snapshot['target'],params,command,
                    **({'before_dispatch':menu_guard} if menu_guard else {}),
                    **({'proof_history':proof_history} if proof_history is not None else {}),
                    **({'proof_isolated':True} if proof_isolated else {}),
                    **({'proof_scale':proof_scale} if proof_scale>1 else {}))
                if command!='text.proof':
                    self.snapshot=None;self.plan=None;self.table_layout_plan=self.table_layout_request=None
                app.desktop.layer_context=dict(app.bridge.layer_context)
                return result
            finally:await app.broadcast({'type':'operation','busy':app.bridge.busy})
