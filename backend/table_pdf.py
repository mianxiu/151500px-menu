"""Compose the table in document pixels and emit one transparent vector PDF."""
import atexit
from collections import OrderedDict
from dataclasses import dataclass
import hashlib
import json
import logging
import math
import os
import re
from queue import Empty, Queue
import subprocess
from threading import Lock, Thread
from io import BytesIO

from pypdf import PdfWriter
from pypdf.generic import DecodedStreamObject, DictionaryObject, NameObject, RectangleObject

from .paths import ROOT, menu_host_command
from .text_object import source



_GLYPH_TOOL = ROOT / 'native/MenuHost.exe'
_WPF_TOOL = ROOT / 'native/control/ControlHost.exe'
log = logging.getLogger(__name__)
_CELL_LINE_HEIGHT = 1.2
_CELL_BASELINE = .85
_MAX_GLYPH_RESPONSE = 32 * 1024 * 1024
_MAX_TABLE_PREVIEW_BYTES = 1024 * 1024
_PDF_COORDINATE = re.compile(r'-?\d+(?:\.\d+)?')
_PATH_OPERANDS = {'m': 2, 'l': 2, 'c': 6, 'h': 0, 'f': 0, 'f*': 0}
_glyph_lock = Lock()
_glyph_cache = OrderedDict()
_glyph_workers = {False: None, True: None}


def _receive_glyphs(stream, responses):
    try:
        while line := stream.readline(_MAX_GLYPH_RESPONSE + 1):
            responses.put(line)
            if len(line) > _MAX_GLYPH_RESPONSE:
                break
    except (OSError, ValueError):
        pass
    finally:
        responses.put(None)


def _stop_glyph_worker(wpf=None):
    slots = (False, True) if wpf is None else (bool(wpf),)
    for slot in slots:
        entry = _glyph_workers.get(slot)
        _glyph_workers[slot] = None
        if entry is None:
            continue
        process, _ = entry
        try:
            process.stdin.close()
        except OSError:
            pass
        try:
            process.wait(timeout=1)
        except subprocess.TimeoutExpired:
            process.terminate()
            process.wait(timeout=3)
        finally:
            process.stdout.close()


def close_glyph_worker():
    with _glyph_lock:
        _stop_glyph_worker()


atexit.register(close_glyph_worker)


def _request_bytes(payload):
    return json.dumps(payload, ensure_ascii=True, allow_nan=False, separators=(',', ':')).encode('ascii') + b'\n'


def _read_outline_path(path):
    if not isinstance(path, str) or not path:
        raise ValueError('字形路径无效')
    for row in path.splitlines():
        *coordinates, command = row.split() or ('',)
        if (command not in _PATH_OPERANDS or len(coordinates) != _PATH_OPERANDS[command] or
                any(not _PDF_COORDINATE.fullmatch(value) for value in coordinates)):
            raise ValueError('字形路径含有无效指令')
    return path


def _read_glyph_response(raw, payload, *, missing_ok):
    if not raw or len(raw) > _MAX_GLYPH_RESPONSE:
        raise ValueError('字形响应不完整或超出大小限制')
    value = json.loads(raw)
    if not isinstance(value, dict) or type(value.get('status')) is not int:
        raise ValueError('字形响应格式无效')
    status = value['status']
    if status == 3 and missing_ok:
        return None
    if status:
        message = value.get('message')
        raise RuntimeError(f'字形排版失败 {message[:500]}' if isinstance(message, str) else '字形排版失败')
    if value.get('bold', False) is not payload.get('bold', False):
        raise ValueError('字形组件返回的字重与请求不符')
    if value.get('wraps', False) is not ('wraps' in payload):
        raise ValueError('字形组件未确认表格自动换行')
    return _validate_outlines(value.get('outlines'), payload)


def _validate_outlines(outlines, payload):
    point = 'lines' in payload
    samples = payload['lines'] if point else payload['cells']
    if not isinstance(outlines, list) or len(outlines) != len(samples):
        raise ValueError('字形数与草稿不一致')
    for outline, sample in zip(outlines, samples, strict=True):
        bounds = outline.get('bounds') if isinstance(outline, dict) else None
        if (not isinstance(bounds, list) or len(bounds) != 4 or
                any(type(v) not in (int, float) or not -10000000 <= v <= 10000000
                    for v in (*bounds, outline.get('advance'), outline.get('baseline'))) or
                min(bounds[2:]) <= 0 or min(outline['advance'], outline['baseline']) < 0):
            raise ValueError('字形度量无效')
        if 'wraps' in payload or (point and 'width' in sample):
            height, line_count = outline.get('height'), outline.get('line_count')
            if (type(height) not in (int, float) or not 0 < height <= 10000000 or
                    type(line_count) is not int or not 1 <= line_count <= 256):
                raise ValueError('自动换行的行度量无效')
        if point:
            runs = outline.get('runs')
            if not isinstance(runs, list) or not runs:
                raise ValueError('文字轮廓缺少样式')
            for run in runs:
                index = run.get('run') if isinstance(run, dict) else None
                if type(index) is not int or not 0 <= index < len(sample['runs']):
                    raise ValueError('文字轮廓样式无效')
                _read_outline_path(run.get('path'))
        else:
            _read_outline_path(outline.get('path'))
    return outlines


def _worker_request(payload, *, wpf=False):
    slot = bool(wpf)
    entry = _glyph_workers.get(slot)
    if entry is None or entry[0].poll() is not None:
        _stop_glyph_worker(slot)
        cmd = [str(_WPF_TOOL), '--table-glyphs-daemon'] if slot else menu_host_command('--glyph-outlines-daemon')
        process = subprocess.Popen(cmd, stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
        responses = Queue()
        Thread(target=_receive_glyphs, args=(process.stdout, responses),
               name='photoshop-glyph-outlines-wpf' if slot else 'photoshop-glyph-outlines', daemon=True).start()
        entry = (process, responses)
        _glyph_workers[slot] = entry
    process, responses = entry
    process.stdin.write(_request_bytes(payload))
    process.stdin.flush()
    return responses.get(timeout=30)


def _request_outlines(payload, *, missing_ok):
    try:
        return _read_glyph_response(_worker_request(payload), payload, missing_ok=missing_ok)
    except FileNotFoundError:
        raise  # The one-shot command uses the same missing executable.
    except (Empty, OSError, ValueError):
        _stop_glyph_worker(False)
    # The worker is isolated and read-only. A failed transport may be retried
    # once in a fresh process. A confirmed unsupported face is never retried.
    result = subprocess.run([str(_GLYPH_TOOL), '--glyph-outlines'], input=_request_bytes(payload),
                            capture_output=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode:
        raise ValueError('DirectWrite 字形组件未能完成排版')
    return _read_glyph_response(result.stdout, payload, missing_ok=missing_ok)


def _request_wpf(payload):
    family = payload['family']
    try:
        return _read_glyph_response(_worker_request(payload,wpf=True), payload, missing_ok=bool(family))
    except (Empty, OSError, ValueError):
        _stop_glyph_worker(True)
    bold = payload.get('bold') is True
    options = ['--table-glyphs-daemon'] if bold else ['--text-glyphs', family] if family else ['--table-glyphs']
    result = subprocess.run([str(_WPF_TOOL), *options], input=_request_bytes(payload if bold else payload['cells']),
                            capture_output=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
    if family and result.returncode == 3:
        return None
    if result.returncode:
        raise ValueError('表格字形排版失败 ' + result.stderr.decode('utf-8','replace')[:500])
    if len(result.stdout) > _MAX_GLYPH_RESPONSE:
        raise ValueError('表格字形响应超出大小限制')
    if bold:
        return _read_glyph_response(result.stdout, payload, missing_ok=bool(family))
    return _validate_outlines([json.loads(row) for row in result.stdout.splitlines()], payload)


def _cached_glyphs(keys, request):
    if not keys:
        return []
    with _glyph_lock:
        additions = list(dict.fromkeys(key for key in keys if key not in _glyph_cache))
        if additions:
            outlines = request(additions)
            if outlines is None:
                return None
            _glyph_cache.update(zip(additions, outlines, strict=True))
        found = []
        for key in keys:
            found.append(_glyph_cache[key])
            _glyph_cache.move_to_end(key)
        while len(_glyph_cache) > 2048:
            _glyph_cache.popitem(last=False)
        return found


def _point_glyphs(lines, directory):
    # Include style ranges, tracking, explicit pairs and the verified host
    # private-font location in the key. Point and table records cannot mix.
    keys = [('point', str(directory or ''), _request_bytes(line)) for line in lines]

    def request(items):
        payload = {'directory': items[0][1], 'lines': [json.loads(line) for _, _, line in items]}
        return _request_outlines(payload, missing_ok=True)

    try:
        return _cached_glyphs(keys, request)
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired):
        return None  # Before any PDF exists, the original compositor can render.


def _number(value):
    if not math.isfinite(value):
        raise ValueError('表格坐标无效')
    return f'{value:.6f}'.rstrip('0').rstrip('.') or '0'


def _op(*parts):
    return ' '.join(_number(v) if isinstance(v, (int, float)) else v for v in parts)


def _rect(x, y, w, h, radius):
    r = max(0, min(radius, w / 2, h / 2))
    if not r:
        return _op(x, y, w, h, 're')
    right, bottom, k = x + w, y + h, r * .55228475
    return '\n'.join((_op(x+r, y, 'm', right-r, y, 'l'),
        _op(right-r+k, y, right, y+r-k, right, y+r, 'c', right, bottom-r, 'l'),
        _op(right, bottom-r+k, right-r+k, bottom, right-r, bottom, 'c', x+r, bottom, 'l'),
        _op(x+r-k, bottom, x, bottom-r+k, x, bottom-r, 'c', x, y+r, 'l'),
        _op(x, y+r-k, x+r-k, y, x+r, y, 'c h')))


def _color(rgb):
    return _op(*(v / 255 for v in rgb), 'rg')


def _fit_sides(sides, width, height, fraction):
    top, right, bottom, left = sides
    x = min(1, width*fraction/(left+right)) if left+right else 1
    y = min(1, height*fraction/(top+bottom)) if top+bottom else 1
    return top*y, right*x, bottom*y, left*x


def _cell_insets(style, width, height, density, rule, tags):
    default_margin = min(3*density, width/8, height/8) if tags else 0
    margin = style.get('margin_sides', (style.get('margin', default_margin),)*4)
    top, right, bottom, left = _fit_sides(margin, width, height, .8)
    width, height = width-right-left, height-top-bottom
    stroke_limit = min(width,height)*.49 if 'border_width' in style else min(width/12,height/12)
    cell_rule = min(rule,stroke_limit) if 'margin' in style or 'margin_sides' in style else rule
    default_padding = min(4*density,width/8,height/8)
    padding = min(style.get('padding',default_padding),width/3,height/3)
    content = (padding,)*4 if 'padding_sides' not in style else _fit_sides(style['padding_sides'],width,height,2/3)
    return (top,right,bottom,left),tuple(max(cell_rule,n) for n in content),cell_rule


def _cached_table_glyphs(cells, family, bold, engine, reader):
    if type(bold) is not bool:
        raise ValueError('表格字重无效')
    keys = [(engine, family, bold, cell) for cell in cells]

    def request(items):
        payload = {'family': family, 'cells': [cell for _, _, _, cell in items]}
        if bold:
            payload['bold'] = True
        return reader(payload)

    return _cached_glyphs(keys, request)


def _directwrite_table_glyphs(cells, *, text_family=None, bold=False):
    return _cached_table_glyphs(cells, text_family, bold, 'table-directwrite',
                                lambda payload: _request_outlines(payload, missing_ok=True))


def _glyphs(cells, *, text_family=None, bold=False):
    try:
        return _cached_table_glyphs(cells, text_family, bold, 'table-wpf', _request_wpf)
    except FileNotFoundError as error:
        raise ValueError('缺少表格字形排版组件 ControlHost.exe') from error
    except subprocess.TimeoutExpired as error:
        raise ValueError('表格排版超时') from error
    except RuntimeError as error:
        raise ValueError(str(error)) from error


def _visible_cell(value):
    return any(not c.isspace() and c not in '\u200b\u200c\u200d\ufeff' for c in value)


def _table_outlines(rows, family, bold_header):
    glyph_options = {'text_family': family} if family else {}
    regular, bold = {}, {}
    for row, values in enumerate(rows):
        cells = bold if row == 0 and bold_header else regular
        for value in values:
            for line in value.split('\n'):
                if _visible_cell(line):
                    cells[line] = None

    def read_batches(reader):
        for weight, cells in ((False, regular), (True, bold)):
            values = list(cells)
            options = dict(glyph_options, text_family=family, bold=True) if weight else glyph_options
            for start in range(0, len(values), 96):
                group = values[start:start+96]
                outlines = reader(group, **options)
                if outlines is None:
                    raise ValueError('所选表格字体无法生成全部单元格的矢量字形，请选择包含这些字符的字体')
                for value, outline in zip(group, outlines, strict=True):
                    yield (value, weight), outline

    if (regular or bold) and os.environ.get('PX_MENU_DIRECTWRITE_TABLE_TRIAL') == '1':
        try:
            # Resolve every batch before yielding any native outlines so a
            # late fallback cannot mix engines in the same PDF.
            outlines = list(read_batches(_directwrite_table_glyphs))
        except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired):
            log.warning('DirectWrite 表格试验回退到已验证的 WPF 字形')
        else:
            log.info('DirectWrite 表格试验使用原生字形')
            yield from outlines
            return
    yield from read_batches(_glyphs)


def _draw_cell_lines(ops, value, bold, forms, box, em, align, vertical, ink):
    lines = [forms.get((line,bold)) for line in value.split('\n')]
    if not any(lines):
        return
    x,y,width,height = box
    step = em*_CELL_LINE_HEIGHT
    max_width = max(max(line[3],line[6]) for line in lines if line is not None)*em/100
    shrink = min(1,width/max_width,height/(len(lines)*step))
    if shrink<1:
        em *= shrink*.98
        step = em*_CELL_LINE_HEIGHT
    scale = em/100
    if scale<1e-4:
        raise ValueError('表格单元格过小')
    spare = height-len(lines)*step
    top = y+(spare if vertical=='bottom' else spare/2 if vertical=='center' else 0)
    ops.extend(['q',_rect(x,top,width,len(lines)*step,0)+' W n'])
    for index, outline in enumerate(lines):
        if outline is None:
            continue
        name,_,_,_,_,baseline,advance = outline
        extra = width-advance*scale
        left = x+(extra if align=='right' else extra/2 if align=='center' else 0)
        baseline_y = top+index*step+em*_CELL_BASELINE
        ops.append(_op('q',ink,scale,0,0,scale,left,baseline_y-baseline*scale,'cm',name,'Do Q'))
    ops.append('Q')


@dataclass(frozen=True)
class _WrappedTableLayout:
    row_heights: list[float]
    row_extra: float
    insets: list[tuple]
    cells: dict[tuple[int,int], tuple[str,float,str,bool]]
    outlines: dict[tuple[str,float,str,bool], dict]


def _wrapped_outlines(samples, family, bold):
    keys = [('table-wrap', family, bold, *sample) for sample in samples]
    def request(items):
        payload = {'family': family, 'cells': [cell for _, _, _, cell, _, _ in items],
                   'wraps': [{'width': width, 'align': align} for _, _, _, _, width, align in items]}
        if bold:
            payload['bold'] = True
        return _request_outlines(payload, missing_ok=True)
    try:
        result = _cached_glyphs(keys, request)
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        raise ValueError('无法核对表格的 DirectWrite 自动换行，请检查字形组件') from error
    if result is None:
        raise ValueError('当前字体或列宽无法生成表格自动换行轮廓')
    return result


def _wrap_table(model, edges, rule, em, bold_header):
    rows, canvas, style = model['table'], model['canvas'], model['style']
    tags = style.get('mode')=='tags'
    height, density = canvas['height'], canvas['resolution']/72
    nominal_row_h = height / len(rows)
    # Reserve vertical insets against the nominal row height so multi-row tables
    # don't over-reserve vertical padding while keeping break widths independent of row growth.
    insets = [_cell_insets(style, right-left, nominal_row_h, density, rule, tags)
              for left, right in zip(edges, edges[1:])]
    column_align = style.get('alignments', ['inherit']*len(insets))
    default_align = model.get('align', 'left')
    required = [0.0]*len(rows)
    samples = {False: {}, True: {}}
    cells = {}
    for row, values in enumerate(rows):
        bold = row == 0 and bold_header
        for col, value in enumerate(values):
            margin, padding, _ = insets[col]
            vertical = margin[0]+margin[2]+padding[0]+padding[2]
            required[row] = max(required[row], vertical+em*_CELL_LINE_HEIGHT*(value.count('\n')+1))
            if not _visible_cell(value):
                continue
            width = edges[col+1]-edges[col]-margin[1]-margin[3]-padding[1]-padding[3]
            if width<=0 or width*100/em<.01:
                raise ValueError('表格列宽不足以自动换行')
            align = default_align if column_align[col]=='inherit' else column_align[col]
            sample = value,width*100/em,align
            key = (*sample,bold)
            samples[bold].setdefault(sample, []).append((row,vertical))
            cells[row,col] = key
    outlines = {}
    for bold, requests in samples.items():
        batch = list(requests)
        for start in range(0,len(batch),16):
            group = batch[start:start+16]
            for sample, outline in zip(group,_wrapped_outlines(group,style.get('font_family'),bold),strict=True):
                _, y, _, ink_height = outline['bounds']
                ink_top = min(0,y)
                block_height = (max(outline['height'],y+ink_height)-ink_top)*em/100
                for row, vertical in requests[sample]:
                    required[row] = max(required[row],vertical+block_height)
                outlines[(*sample,bold)] = {**outline, 'block_height': block_height, 'top_overhang': -ink_top*em/100}
    spare = height - sum(required)
    if spare < -1e-6:
        raise ValueError('当前表格高度无法容纳自动换行，请增加表格高度')
    spare = max(0.0,spare)
    weights = style.get('row_weights')
    if weights is None:
        extra = spare/len(rows)
        heights = [value+extra for value in required]
    else:
        total = sum(weights)
        heights = [value+spare*weight/total for value,weight in zip(required,weights,strict=True)]
    return _WrappedTableLayout(heights,spare,insets,cells,outlines)


def _draw_wrapped_cell(ops, name, outline, box, em, vertical, ink):
    x,y,width,height = box
    spare = max(0, height-outline['block_height'])
    top = y+outline['top_overhang']+(spare if vertical=='bottom' else spare/2 if vertical=='center' else 0)
    scale = em/100
    ops.extend(['q',_rect(x,y,width,height,0)+' W n',
                _op(ink,scale,0,0,scale,x,top,'cm',name,'Do Q')])


def _table_rules(ops, width, height, edges, row_edges, radius, rule, kind, color, header_rule):
    count = len(row_edges)-1
    if kind in ('grid','outer'):
        stroke_ink = _op(*(v / 255 for v in color), 'RG') if color else _op(.125, 'G')
        ops.extend([_op(stroke_ink,rule,'w'),_rect(rule/2,rule/2,width-rule,height-rule,radius-rule/2)+' S'])
    if kind=='grid':
        row_indices = range(1, count)
    elif kind=='horizontal':
        row_indices = range(count+1)
    elif kind=='three-line':
        row_indices = (0,1,count) if count>1 else (0,count)
    else:
        row_indices = (1,) if header_rule and count>1 else ()
    if kind!='grid' and not row_indices:
        return
    ops.extend(['q',_rect(0,0,width,height,radius)+' W n',_color(color) if color else '.125 g'])
    if kind=='grid':
        ops.extend(_op(x-rule/2,0,rule,height,'re f') for x in edges[1:-1])
    for row in row_indices:
        if row == 0 or row == count:
            ops.append(_op(radius,0 if row == 0 else height-rule,width-2*radius,rule,'re f'))
        else:
            ops.append(_op(0,row_edges[row]-rule/2,width,rule,'re f'))
    ops.append('Q')


@dataclass(frozen=True)
class _TableForm:
    name: str
    bounds: tuple
    path: str


@dataclass(frozen=True)
class _TableCellFrame:
    outer: tuple
    content: tuple
    lines: int


@dataclass(frozen=True)
class TableLayout:
    source_sha256: str
    width: float
    height: float
    density: float
    rows: tuple
    row_extra: float
    columns: tuple
    cells: tuple
    forms: tuple[_TableForm, ...]
    commands: tuple[str, ...]

    def preview(self, *, renderer=None):
        # The PDF page changes from document pixels to points and flips Y.
        # The preview starts in top-left document pixels and uses the same paint operators.
        value = {'schema': 1, 'size': [self.width,self.height], 'density': self.density,
                 'row_edges': self.rows, 'row_extra': self.row_extra, 'column_edges': self.columns,
                 'cells': [[{'outer': cell.outer, 'content': cell.content, 'lines': cell.lines}
                            for cell in row] for row in self.cells]}
        if renderer=='direct2d':
            from .table_preview import native_drawing
            value['drawing']=native_drawing(self)
        elif renderer is None:
            value.update(forms=[{'name': form.name, 'bounds': form.bounds, 'path': form.path} for form in self.forms],
                         commands=self.commands[1:])
        else:
            raise ValueError('表格预览绘制方式不受支持')
        if len(json.dumps(value,separators=(',',':'),allow_nan=False).encode('ascii'))>_MAX_TABLE_PREVIEW_BYTES:
            raise ValueError('表格矢量预览超出大小限制')
        return value


def prepare_wrap(model):
    if not model.get('style',{}).get('wrap'):
        raise ValueError('当前表格未启用自动换行')
    return _compose(model)


def _compose(model, progress=None):
    digest = hashlib.sha256(source(model)).hexdigest()
    rows, canvas = model['table'], model['canvas']
    style = model.get('style', {})
    width, height = canvas['width'], canvas['height']
    density = canvas['resolution'] / 72
    forms, resources = {}, []
    if progress:
        progress('正在生成表格字形')
    weights = style.get('weights', [1]*len(rows[0]))
    edges = [0]
    for weight in weights:
        edges.append(edges[-1]+width*weight/sum(weights))
    row_h = height / len(rows)
    smallest = min(b-a for a,b in zip(edges,edges[1:]))
    stroke_limit = min(smallest,row_h)*.49 if 'border_width' in style else min(smallest/12,row_h/12)
    rule = min(style.get('border_width',density),stroke_limit)
    tags = style.get('mode')=='tags'
    separated = tags or style.get('margin',0)>0 or any(style.get('margin_sides',()))
    radius = style.get('radius',0)
    outer = min(radius,smallest/2,row_h/2)
    fill, alternate = style.get('fill'), style.get('alternate_fill')
    cell_fills = style.get('cell_fills') or {}
    header = style.get('header',False)
    header_fill = style.get('header_fill') if header else None
    header_text_color = style.get('header_text_color') if header else None
    header_rule = header and not tags and len(rows) > 1 and style.get('header_rule',False)
    border_kind = style.get('border_style','grid') if not tags else 'grid'
    cell_outline = border_kind=='grid' and (not tags or style.get('tag_border',True))
    content_rule = rule if cell_outline or (not tags and border_kind!='none') or header_rule else 0
    bold_header = header and style.get('header_bold',False)
    font_size = style.get('font_size')
    nominal_em = font_size*density if font_size is not None else min(12*density,row_h*.55)
    wrap = _wrap_table(model,edges,content_rule,nominal_em,bold_header) if style.get('wrap') else None
    row_heights = wrap.row_heights if wrap else [row_h]*len(rows)
    if wrap:
        row_edges = [0.]
        for row_height in row_heights:
            row_edges.append(row_edges[-1]+row_height)
        row_edges[-1]=height
        rule = min(rule,min(row_heights)*.49)
        outer = min(radius,smallest/2,min(row_heights)/2)
    else:
        row_edges = [row*row_h for row in range(len(rows)+1)]
    outlines = wrap.outlines.items() if wrap else _table_outlines(rows,style.get('font_family'),bold_header)
    for i, (key, outline) in enumerate(outlines):
        x, y, w, h = outline['bounds']
        if not all(math.isfinite(v) for v in (x,y,w,h)) or min(w,h)<=0:
            raise ValueError('单元格没有可见的矢量轮廓')
        name = f'/C{i}'
        resources.append(_TableForm(name,(x-.02,y-.02,x+w+.02,y+h+.02),outline['path']))
        forms[key] = name, x, y, w, h, outline.get('baseline', y+h), outline.get('advance',w)

    border_color = style.get('border_color')
    stroke_ink = _op(*(v / 255 for v in border_color), 'RG') if border_color else _op(.125, 'G')
    ops = [_op(1/density,0,0,-1/density,0,height/density,'cm')]
    if not separated:
        if fill:
            ops.extend([_color(fill),_rect(0,0,width,height,outer)+' f'])
        if header_fill:
            ops.extend(['q',_rect(0,0,width,height,outer)+' W n',_color(header_fill),_op(0,0,width,row_heights[0],'re f'),'Q'])
        if alternate:
            ops.extend(['q',_rect(0,0,width,height,outer)+' W n',_color(alternate)])
            ops.extend(_op(0,row_edges[r],width,row_heights[r],'re f') for r in range(1,len(rows),2))
            ops.append('Q')
        if cell_fills:
            ops.extend(['q',_rect(0,0,width,height,outer)+' W n'])
            for r in range(len(rows)):
                for c in range(len(rows[0])):
                    custom_fill = cell_fills.get(f'{r},{c}')
                    if custom_fill is not None:
                        ops.extend([_color(custom_fill),_op(edges[c],row_edges[r],edges[c+1]-edges[c],row_heights[r],'re f')])
            ops.append('Q')
        _table_rules(ops,width,height,edges,row_edges,outer,rule,border_kind,border_color,header_rule)
    vertical_align = style.get('vertical_align', 'top' if 'padding_sides' in style else 'center')
    nominal_scale = nominal_em/100
    single_cells = {(value,r==0 and bold_header) for r,row in enumerate(rows) for value in row if '\n' not in value}
    baseline_ratios = {}
    for bold in (False,True):
        outlines = [outline for key,outline in forms.items() if key in single_cells and key[1]==bold]
        above = max((b-y for _,_,y,_,_,b,_ in outlines), default=0)
        below = max((y+h-b for _,_,y,_,h,b,_ in outlines), default=0)
        baseline_ratios[bold] = (above-below)/2
    if separated:
        if border_kind!='grid':
            _table_rules(ops,width,height,edges,row_edges,outer,rule,border_kind,border_color,header_rule)
        elif header_rule:
            _table_rules(ops,width,height,edges,row_edges,outer,rule,'none',border_color,True)
    frames = []
    for r,row in enumerate(rows):
        if wrap:
            frames.append([])
        for c,value in enumerate(row):
            bold = r==0 and bold_header
            key = value,bold
            span = edges[c+1]-edges[c]
            margin, padding, cell_rule = wrap.insets[c] if wrap else _cell_insets(style,span,row_h,density,content_rule,tags)
            mt, mr, mb, ml = margin
            x,y,w,h = edges[c]+ml,row_edges[r]+mt,span-mr-ml,row_heights[r]-mt-mb
            if wrap:
                cell_rule = min(cell_rule, min(w,h)*.49)
            pt, pr, pb, pl = padding
            custom_fill = cell_fills.get(f'{r},{c}')
            bg = custom_fill if custom_fill is not None else (header_fill if r==0 and header_fill else alternate if r%2 and alternate else fill)
            has_ink = _visible_cell(value)
            if wrap:
                line_count = wrap.outlines[wrap.cells[r,c]]['line_count'] if has_ink else value.count('\n')+1
                frames[-1].append(_TableCellFrame((x,y,w,h),(x+pl,y+pt,w-pl-pr,h-pt-pb),line_count))
            if separated and (not tags or has_ink):
                if bg:
                    ops.extend([_color(bg),_rect(x,y,w,h,radius)+' f'])
                if cell_outline:
                    ops.extend([_op(stroke_ink,cell_rule,'w'),
                        _rect(x+cell_rule/2,y+cell_rule/2,w-cell_rule,h-cell_rule,radius-cell_rule/2)+' S'])
            if not has_ink:
                continue
            scale = nominal_scale if font_size is not None else min(12*density,h*.55)/100
            align = style.get('alignments',['inherit']*len(row))[c]
            if align=='inherit':
                align = model.get('align','left')
            tone = 1 if bg and sum(a*b for a,b in zip(bg,(.299,.587,.114)))<255*.42 else .125
            color = header_text_color if r==0 and header_text_color else style.get('text_color')
            ink = _color(color) if color is not None else _op(tone,'g')
            if wrap:
                cell = wrap.cells[r,c]
                _draw_wrapped_cell(ops,forms[cell][0],wrap.outlines[cell],
                    (x+pl,y+pt,w-pl-pr,h-pt-pb),nominal_em,vertical_align,ink)
                continue
            if '\n' in value:
                _draw_cell_lines(ops,value,bold,forms,(x+pl,y+pt,w-pl-pr,h-pt-pb),scale*100,align,vertical_align,ink)
                continue
            name,gx,gy,gw,gh,baseline,_ = forms[key]
            shrink = min(1,(w-pl-pr)/(gw*scale),(h-pt-pb)/(gh*scale))
            if shrink < 1:
                scale *= shrink*.98
            if scale<1e-4:
                raise ValueError('表格单元格过小')
            left = pl+(w-pl-pr-gw*scale)/2 if align=='center' else w-pr-gw*scale if align=='right' else pl
            if vertical_align == 'top':
                top = pt
            elif vertical_align == 'bottom':
                top = h-pb-gh*scale
            else:
                top = pt+(h-pt-pb)/2+baseline_ratios[bold]*scale+(gy-baseline)*scale
                top = max(pt,min(h-pb-gh*scale,top))
            ops.append(_op('q',ink,scale,0,0,scale,x+left-gx*scale,y+top-gy*scale,'cm',name,'Do Q'))
        if progress:
            progress(f'表格已排版 {r+1}/{len(rows)} 行')
    return TableLayout(digest,width,height,density,tuple(row_edges),wrap.row_extra if wrap else 0.,tuple(edges),
                       tuple(tuple(row) for row in frames),tuple(resources),tuple(ops))


def render(model, path, progress=None, *, table_layout=None):
    if table_layout is None:
        table_layout = _compose(model,progress)
    elif (type(table_layout) is not TableLayout or not model.get('style',{}).get('wrap') or
            table_layout.source_sha256!=hashlib.sha256(source(model)).hexdigest()):
        raise ValueError('表格来源与已核对的矢量预览不一致')
    writer = PdfWriter()
    page = writer.add_blank_page(table_layout.width/table_layout.density,table_layout.height/table_layout.density)
    resources = DictionaryObject()
    page[NameObject('/Resources')] = DictionaryObject({NameObject('/XObject'):resources})
    for form in table_layout.forms:
        glyph = DecodedStreamObject()
        glyph.set_data(form.path.encode('ascii'))
        glyph = glyph.flate_encode()
        glyph.update({NameObject('/Type'):NameObject('/XObject'),NameObject('/Subtype'):NameObject('/Form'),
                      NameObject('/BBox'):RectangleObject(form.bounds),NameObject('/Resources'):DictionaryObject()})
        resources[NameObject(form.name)] = writer._add_object(glyph)
    content = DecodedStreamObject()
    content.set_data(('\n'.join(table_layout.commands)+'\n').encode('ascii'))
    page[NameObject('/Contents')] = writer._add_object(content.flate_encode())
    buffer = BytesIO()
    writer.write(buffer)
    if buffer.tell()>16777216:
        raise ValueError('表格 PDF 超出 16 MiB')
    with path.open('xb') as stream:
        stream.write(buffer.getbuffer())
    return path
