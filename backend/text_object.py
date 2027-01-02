"""Editable source carried in the vector object's layer XMP, without executable data."""
import hashlib
import json
import math
from xml.dom import Node
from .text_list import packet,RDF

NAMESPACE='https://15100px.menu/ns/text-object/1.0/'
MAX_SOURCE=524288
MAX_XMP=2097152
TABLE_FONT_FAMILIES=('Microsoft YaHei','SimSun','SimHei','Arial','Calibri','Times New Roman')
TABLE_BORDER_STYLES=('grid','horizontal','three-line','outer','none')
TABLE_MODES=('grid','tags','flow-tags')
TABLE_FLOW_ALIGNS=('left','center','right','justify')
TABLE_MAX_ROWS=24
TABLE_MAX_COLUMNS=12


def table_cells(rows):
    if (not isinstance(rows,list) or not 1<=len(rows)<=TABLE_MAX_ROWS or not isinstance(rows[0],list) or
            not 1<=len(rows[0])<=TABLE_MAX_COLUMNS):
        raise ValueError(f'表格支持 1–{TABLE_MAX_ROWS} 行、1–{TABLE_MAX_COLUMNS} 列')
    for row in rows:
        if not isinstance(row,list) or len(row)!=len(rows[0]):raise ValueError('表格各行列数必须相同')
        for cell in row:
            if not isinstance(cell,str) or len(cell)>128 or any((ord(c)<32 and c!='\n') or 0xd800<=ord(c)<=0xdfff for c in cell):
                raise ValueError('单元格支持最多 128 个字符及换行')
    return rows


def table_position(value):
    if not isinstance(value,list) or len(value)!=2 or any(type(n) not in (int,float) or not 0<=n<=1 for n in value):
        raise ValueError('表格位置超出画布')
    return value


def table_layout(value):
    if (not isinstance(value,dict) or not value or set(value)-{'width','height','align'} or
            any(type(value[k]) is not int or not 1<=value[k]<=30000 for k in ('width','height') if k in value) or
            value.get('align','left') not in ('left','center','right')):
        raise ValueError('表格宽高或对齐方式无效')
    return value


def _validate_cell_color_map(mapping, columns, max_rows, label):
    if not isinstance(mapping,dict) or len(mapping)>TABLE_MAX_ROWS*TABLE_MAX_COLUMNS:
        raise ValueError(f'{label}设置无效')
    for coord,color in mapping.items():
        if not isinstance(coord,str) or ',' not in coord:
            raise ValueError(f'{label}坐标无效')
        parts=coord.split(',')
        if len(parts)!=2 or any(not part.isdigit() or (len(part)>1 and part.startswith('0')) for part in parts):
            raise ValueError(f'{label}坐标无效')
        r_idx,c_idx=int(parts[0]),int(parts[1])
        if not (0<=r_idx<max_rows and 0<=c_idx<columns):
            raise ValueError(f'{label}坐标超出表格范围')
        if not isinstance(color,list) or len(color)!=3 or any(type(x) is not int or not 0<=x<=255 for x in color):
            raise ValueError(f'{label}颜色无效')


def _validate_merges(merges, columns, max_rows):
    if not isinstance(merges,list) or len(merges)>TABLE_MAX_ROWS*TABLE_MAX_COLUMNS:
        raise ValueError('合并单元格设置无效')
    occupied=set()
    for span in merges:
        if (not isinstance(span,list) or len(span)!=4 or
                any(type(v) is not int for v in span)):
            raise ValueError('合并单元格范围无效')
        r,c,rs,cs=span
        if (r<0 or c<0 or rs<1 or cs<1 or (rs==1 and cs==1) or
                r+rs>max_rows or c+cs>columns):
            raise ValueError('合并单元格超出表格范围')
        for rr in range(r,r+rs):
            for cc in range(c,c+cs):
                if (rr,cc) in occupied:
                    raise ValueError('合并单元格存在重叠')
                occupied.add((rr,cc))


def table_style(value, columns, *, rows=None):
    if not isinstance(value,dict) or set(value)-{'weights','alignments','fill','alternate_fill','padding','radius','mode',
            'padding_sides','margin','margin_sides','font_family','font_size','text_color','vertical_align',
            'header','header_fill','header_text_color','header_bold','header_rule','border_style','border_color','border_width',
            'tag_border','wrap','row_weights','cell_fills','cell_text_colors','cell_border_colors','cell_bolds',
            'merges','first_column_header','first_column_fill','first_column_text_color','first_column_bold',
            'pill','flow_wrap','flow_align','gap_x','gap_y','tag_min_width'}:
        raise ValueError('表格样式无效')
    for name,valid in (
            ('weights',lambda x:type(x) is int and 1<=x<=100000),
            ('alignments',lambda x:x in ('inherit','left','center','right'))):
        if name in value and (not isinstance(value[name],list) or len(value[name])!=columns or
                              not all(valid(x) for x in value[name])):
            raise ValueError('列宽或列对齐与表格列数不一致')
    for key in ('fill','alternate_fill','text_color'):
        fill=value.get(key)
        if fill is not None and (not isinstance(fill,list) or len(fill)!=3 or
                                 any(type(x) is not int or not 0<=x<=255 for x in fill)):
            raise ValueError('表格颜色无效')
    for key in ('header_fill','header_text_color','border_color','first_column_fill','first_column_text_color'):
        if key in value:
            color=value[key]
            if not isinstance(color,list) or len(color)!=3 or any(type(x) is not int or not 0<=x<=255 for x in color):
                raise ValueError('表头颜色或边框颜色无效')
    if any(type(value[key]) is not bool for key in ('header','header_bold','header_rule','first_column_header','first_column_bold') if key in value):
        raise ValueError('表头设置无效')
    if any(type(value[key]) is not bool for key in ('tag_border','pill','flow_wrap') if key in value):
        raise ValueError('标签样式设置无效')
    if 'wrap' in value and type(value['wrap']) is not bool:
        raise ValueError('表格自动换行设置无效')
    if value.get('mode','grid')=='flow-tags' and value.get('wrap') is True:
        raise ValueError('流式标签模式不支持表格单元格自动换行')
    if 'row_weights' in value:
        weights=value['row_weights']
        if (value.get('wrap') is not True or not isinstance(weights,list) or not rows or len(weights)!=rows or
                any(type(weight) is not int or not 1<=weight<=100000 for weight in weights)):
            raise ValueError('自定义行高需要自动换行，且必须与表格行数一致')
    if (value.get('border_style','grid') not in TABLE_BORDER_STYLES or
            'border_width' in value and (type(value['border_width']) not in (int,float) or not .5<=value['border_width']<=12)):
        raise ValueError('表格边框样式或粗细无效')
    if (value.get('mode','grid') not in TABLE_MODES or
            value.get('flow_align','left') not in TABLE_FLOW_ALIGNS or
            value.get('vertical_align','center') not in ('top','center','bottom') or
            any(type(value[key]) is not int or not 0<=value[key]<=15000 for key in ('padding','margin','radius','gap_x','gap_y','tag_min_width') if key in value)):
        raise ValueError('表格样式、内外间距或圆角无效')
    for uniform, sides in (('padding','padding_sides'),('margin','margin_sides')):
        if sides in value and (uniform in value or not isinstance(value[sides],list) or len(value[sides])!=4 or
                               any(type(x) is not int or not 0<=x<=15000 for x in value[sides])):
            raise ValueError('上右下左间距必须为四个独立数值')
    max_rows=rows if rows is not None else TABLE_MAX_ROWS
    if 'cell_fills' in value:
        _validate_cell_color_map(value['cell_fills'],columns,max_rows,'单元格背景色')
    if 'cell_text_colors' in value:
        _validate_cell_color_map(value['cell_text_colors'],columns,max_rows,'单元格文字色')
    if 'cell_border_colors' in value:
        _validate_cell_color_map(value['cell_border_colors'],columns,max_rows,'单元格边框色')
    if 'cell_bolds' in value:
        bolds=value['cell_bolds']
        if not isinstance(bolds,list) or len(bolds)>TABLE_MAX_ROWS*TABLE_MAX_COLUMNS or len(set(bolds))!=len(bolds):
            raise ValueError('单元格加粗设置无效')
        for coord in bolds:
            if not isinstance(coord,str) or ',' not in coord:
                raise ValueError('单元格加粗坐标无效')
            parts=coord.split(',')
            if len(parts)!=2 or any(not part.isdigit() or (len(part)>1 and part.startswith('0')) for part in parts):
                raise ValueError('单元格加粗坐标无效')
            r_idx,c_idx=int(parts[0]),int(parts[1])
            if not (0<=r_idx<max_rows and 0<=c_idx<columns):
                raise ValueError('单元格加粗坐标超出表格范围')
    if 'merges' in value:
        if value.get('mode','grid')!='grid':
            raise ValueError('合并单元格仅支持标准网格模式')
        _validate_merges(value['merges'],columns,max_rows)
    if ('font_family' in value and value['font_family'] not in TABLE_FONT_FAMILIES or
            'font_size' in value and (type(value['font_size']) is not int or not 1<=value['font_size']<=1296)):
        raise ValueError('表格字体或字号无效')
    return value


def source(value):
    if (not isinstance(value,dict) or type(value.get('schema')) is not int or
            not (value['schema']==1 and set(value)=={'schema','canvas','layer'} or
                 value['schema']==2 and set(value)=={'schema','canvas','layer','renderer'} and value['renderer']=='list-v1' or
                 value['schema']==3 and {'schema','canvas','table'}<=set(value)<={'schema','canvas','table','align','style'})):
        raise ValueError('不支持的文字对象源版本')
    canvas=value['canvas']
    if not isinstance(canvas,dict) or set(canvas)!={'width','height','resolution','mode','depth','profile'}:
        raise ValueError('文字对象画布信息无效')
    for key,maximum in [('width',30000),('height',30000),('resolution',9600)]:
        n=canvas[key]
        if type(n) not in (int,float) or not math.isfinite(n) or not 0<n<=maximum:raise ValueError('文字对象画布范围无效')
    if canvas['width']*canvas['height']>64000000 or canvas['mode'] not in ('RGB','CMYK','LAB','GRAYSCALE') or type(canvas['depth']) is not int or canvas['depth'] not in (8,16):
        raise ValueError('文字对象画布范围无效')
    if not isinstance(canvas['profile'],str) or len(canvas['profile'])>1000 or '\0' in canvas['profile']:raise ValueError('文字对象色彩配置无效')
    if value['schema']==3:
        table_cells(value['table'])
        if 'align' in value:table_layout({'align':value['align']})
        if 'style' in value:
            style=table_style(value['style'],len(value['table'][0]),rows=len(value['table']))
            if style.get('mode') in ('tags','flow-tags') and not any(
                    any(not c.isspace() and c not in '\u200b\u200c\u200d\ufeff' for c in cell)
                    for row in value['table'] for cell in row):
                raise ValueError('请先输入标签文字')
        return json.dumps(value,ensure_ascii=False,sort_keys=True,separators=(',',':'),allow_nan=False).encode('utf-8')
    layer=value['layer']
    if not isinstance(layer,dict) or set(layer)!={'name','text','xmp'} or not isinstance(layer['name'],str) or len(layer['name'])>2000 or '\0' in layer['name']:
        raise ValueError('文字对象图层信息无效')
    if not isinstance(layer['xmp'],str) or len(layer['xmp'])>131072:raise ValueError('文字对象图层元数据无效')
    packet(layer['xmp'])
    raw=layer['text']
    if not isinstance(raw,dict) or raw.get('_obj')!='textLayer' or not isinstance(raw.get('textKey'),str):raise ValueError('文字对象正文无效')
    try:length=len(raw['textKey'].encode('utf-16-le'))//2
    except UnicodeError:raise ValueError('文字对象Unicode无效') from None
    if not 1<=length<=20000 or '\0' in raw['textKey'] or '\n' in raw['textKey']:raise ValueError('文字对象正文范围无效')
    for key,field in [('textStyleRange','textStyle'),('paragraphStyleRange','paragraphStyle')]:
        ranges=raw.get(key)
        if not isinstance(ranges,list) or not 1<=len(ranges)<=1024:raise ValueError('文字对象样式范围不完整')
        end=0
        for row in ranges:
            if (not isinstance(row,dict) or type(row.get('from')) is not int or type(row.get('to')) is not int or row['from']!=end or not end<row['to']<=length+1 or
                    not isinstance(row.get(field),dict)):raise ValueError('文字对象样式范围不完整')
            end=row['to']
        if end<length:raise ValueError('文字对象样式范围不完整')
    kerns=raw.get('kerningRange',[])
    if not isinstance(kerns,list) or len(kerns)>length:raise ValueError('文字对象字偶范围无效')
    end=0
    for row in kerns:
        if (not isinstance(row,dict) or row.get('_obj')!='kerningRange' or
                any(type(row.get(key)) is not int for key in ('from','to','kerning')) or
                not end<=row['from']<row['to']<=length):
            raise ValueError('文字对象字偶范围无效')
        end=row['to']
    # Preserve unknown style fields, but never accept object prototypes, paths or executable objects.
    stack=[(value,0)];count=0
    while stack:
        item,depth=stack.pop();count+=1
        if depth>32 or count>100000:raise ValueError('文字对象源结构超出上限')
        if isinstance(item,dict):
            if any(not isinstance(k,str) or k in ('__proto__','prototype','constructor','_path','_target') for k in item):raise ValueError('文字对象源包含无效字段')
            stack.extend((v,depth+1) for v in item.values())
        elif isinstance(item,list):stack.extend((v,depth+1) for v in item)
        elif isinstance(item,str):
            if '\0' in item:raise ValueError('文字对象源包含空字符')
        elif item is not None and type(item) not in (bool,int,float):raise ValueError('文字对象源包含无效值')
        elif type(item) in (int,float) and not math.isfinite(item):raise ValueError('文字对象源包含无效数值')
    try:encoded=json.dumps(value,ensure_ascii=False,sort_keys=True,separators=(',',':'),allow_nan=False).encode('utf-8')
    except (ValueError,UnicodeError):raise ValueError('文字对象源编码无效') from None
    if len(encoded)>MAX_SOURCE:raise ValueError('文字对象源超出上限')
    return encoded


def write(raw,value):
    payload=source(value)
    doc,root,found=packet(raw,namespace=NAMESPACE,field='source',limit=MAX_XMP)
    if found:read(raw)
    for desc,node in found:
        if node.nodeType==Node.ATTRIBUTE_NODE:desc.removeAttributeNode(node)
        else:desc.removeChild(node)
    desc=doc.createElementNS(RDF,'rdf:Description');desc.setAttribute('xmlns:rdf',RDF);desc.setAttributeNS(RDF,'rdf:about','')
    node=doc.createElementNS(NAMESPACE,'pxText:source');node.setAttribute('xmlns:pxText',NAMESPACE)
    envelope={'sha256':hashlib.sha256(payload).hexdigest(),'source':json.loads(payload)}
    node.appendChild(doc.createTextNode(json.dumps(envelope,ensure_ascii=False,separators=(',',':'))))
    desc.appendChild(node);root.appendChild(desc)
    result=doc.toxml()
    if len(result)>MAX_XMP:raise ValueError('文字对象元数据超出上限')
    return result


def read(raw):
    _,_,found=packet(raw,namespace=NAMESPACE,field='source',limit=MAX_XMP)
    if not found:raise ValueError('该文件没有本工具的可编辑文字源')
    desc,node=found[0]
    if desc.getAttributeNS(RDF,'about'):raise ValueError('文字对象源目标无效')
    if node.nodeType==Node.ATTRIBUTE_NODE:text=node.value
    else:
        if any(child.nodeType not in (Node.TEXT_NODE,Node.CDATA_SECTION_NODE) for child in node.childNodes):raise ValueError('文字对象源结构无效')
        text=''.join(child.data for child in node.childNodes)
    def unique(pairs):
        result={}
        for key,value in pairs:
            if key in result:raise ValueError('文字对象源包含重复字段')
            result[key]=value
        return result
    try:value=json.loads(text,object_pairs_hook=unique)
    except (ValueError,RecursionError):raise ValueError('文字对象源JSON无效') from None
    if not isinstance(value,dict) or set(value)!={'sha256','source'} or not isinstance(value['sha256'],str):raise ValueError('文字对象源校验无效')
    payload=source(value['source'])
    if hashlib.sha256(payload).hexdigest()!=value['sha256']:raise ValueError('文字对象源已损坏')
    return json.loads(payload)


def render_hash(raw):
    _,_,found=packet(raw,namespace=NAMESPACE,field='render',limit=MAX_XMP)
    if not found:raise ValueError('文字对象缺少矢量显示校验，未接受更新')
    desc,node=found[0]
    if desc.getAttributeNS(RDF,'about'):raise ValueError('文字对象显示校验目标无效')
    if node.nodeType==Node.ATTRIBUTE_NODE:value=node.value
    else:
        if any(child.nodeType not in (Node.TEXT_NODE,Node.CDATA_SECTION_NODE) for child in node.childNodes):raise ValueError('文字对象显示校验结构无效')
        value=''.join(child.data for child in node.childNodes)
    import re
    if not re.fullmatch('[0-9a-f]{64}',value):raise ValueError('文字对象显示校验无效')
    return value


def render_bounds(raw,canvas):
    _,_,found=packet(raw,namespace=NAMESPACE,field='pageBounds',limit=MAX_XMP)
    if not found:return None
    desc,node=found[0]
    if desc.getAttributeNS(RDF,'about'):raise ValueError('文字对象矢量页面目标无效')
    if node.nodeType==Node.ATTRIBUTE_NODE:value=node.value
    else:
        if any(child.nodeType not in (Node.TEXT_NODE,Node.CDATA_SECTION_NODE) for child in node.childNodes):
            raise ValueError('文字对象矢量页面结构无效')
        value=''.join(child.data for child in node.childNodes)
    try:bounds=json.loads(value)
    except (ValueError,RecursionError):raise ValueError('文字对象矢量页面范围无效') from None
    return page_bounds(bounds,canvas)


def page_bounds(bounds,canvas):
    if (not isinstance(bounds,list) or len(bounds)!=4 or any(type(edge) is not int for edge in bounds) or
            not 0<=bounds[0]<bounds[2]<=round(canvas['width']) or not 0<=bounds[1]<bounds[3]<=round(canvas['height'])):
        raise ValueError('文字对象矢量页面范围无效')
    return bounds


def font_fallbacks(raw,text):
    _,_,found=packet(raw,namespace=NAMESPACE,field='fontFallbacks',limit=MAX_XMP)
    if not found:return []
    desc,node=found[0]
    if desc.getAttributeNS(RDF,'about'):raise ValueError('文字对象回退字体目标无效')
    if node.nodeType==Node.ATTRIBUTE_NODE:value=node.value
    else:
        if any(child.nodeType not in (Node.TEXT_NODE,Node.CDATA_SECTION_NODE) for child in node.childNodes):
            raise ValueError('文字对象回退字体记录无效')
        value=''.join(child.data for child in node.childNodes)
    try:rows=json.loads(value)
    except (ValueError,RecursionError):raise ValueError('文字对象回退字体记录无效') from None
    if not isinstance(rows,list) or len(rows)>1024:raise ValueError('文字对象回退字体范围无效')
    length=len(text.encode('utf-16-le'))//2
    end=0
    for row in rows:
        if (not isinstance(row,list) or len(row)!=3 or any(type(offset) is not int for offset in row[:2])
                or not end<=row[0]<row[1]<=length or not isinstance(row[2],str)
                or not 1<=len(row[2])<=255 or any(ord(ch)<32 for ch in row[2])):
            raise ValueError('文字对象回退字体范围无效')
        end=row[1]
    return rows

def split_sources(existing,params,prepared):
    """Bind the measured UXP ranges to the exact UTF-16 draft and original layer."""
    from . import text_list
    if (prepared.get('kind')!='smart-object' or prepared.get('source')!=existing or
            read(prepared['before_xmp'])!=existing or render_hash(prepared['before_xmp'])!=prepared.get('before_render')):
        raise ValueError('文字对象分组源已改变')
    raw=existing['layer']['text']
    value=params.get('value',raw['textKey'])
    units=value.encode('utf-16-le')
    ends=params['breaks']
    if ends[-1]*2!=len(units):raise ValueError('拆分范围没有覆盖草稿')
    start=0;expected=[]
    for end in ends:
        section=units[2*start:2*end].decode('utf-16-le')
        if end!=ends[-1] and not section.endswith(chr(13)):raise ValueError('拆分位置必须在段落边界')
        text=section.removesuffix(chr(13))
        if text.strip():expected.append((start,start+len(text.encode('utf-16-le'))//2,text))
        start=end
    groups=prepared.get('split_groups')
    if not isinstance(groups,list) or len(groups)!=len(expected) or len(groups)<2:
        raise ValueError('独立文字组数量不一致')
    original_xmp=params.get('list_xmp',existing['layer']['xmp'])
    layout=text_list.layout(original_xmp)
    origins=params.get('origins',range(len(units)//2+1))
    outputs=[]
    for index,(group,(start,end,text)) in enumerate(zip(groups,expected),1):
        if (group.get('from')!=start or group.get('to')!=end or group.get('text',{}).get('textKey')!=text):
            raise ValueError('分组文字与确认的草稿不一致')
        xmp=original_xmp
        if layout:
            rows=[];offset=0
            for paragraph in text.split(chr(13)):
                origin=start+offset if 'list_layout' in params else origins[start+offset]
                previous=next((row for row in layout if row['from']<=origin<row['to']),None)
                if previous is None:raise ValueError('无法核对分组列表的原缩进')
                limit=offset+len(paragraph.encode('utf-16-le'))//2+1
                rows.append({**previous,'from':offset,'to':limit});offset=limit
            xmp=text_list._write(xmp,'layout',{'schema':1,'paragraphs':text_list.paragraphs(rows)})
        name=(existing['layer']['name'][:225]+' · '+str(index))
        model={'schema':1,'canvas':existing['canvas'],'layer':{'name':name,'text':group['text'],'xmp':xmp}}
        digest=hashlib.sha256(source(model)).hexdigest()
        outputs.append({'source':model,'xmp':write(prepared['before_xmp'],model),'source_sha256':digest})
    if sum(len(row['xmp'].encode()) for row in outputs)>2*1024*1024:
        raise ValueError('分组文字源总量超过回读上限')
    return outputs
