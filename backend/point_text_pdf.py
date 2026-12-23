"""Compose simple horizontal point type in its original document coordinates."""
import math
import os
import re
from dataclasses import dataclass
from io import BytesIO

from pypdf import PdfWriter
from pypdf.generic import DecodedStreamObject, NameObject

from .table_pdf import _color, _glyphs, _op, _point_glyphs
from .text_object import page_bounds


# Preserve the current single-style production scope until the additional
# DirectWrite point layouts complete matched Photoshop acceptance.
FAMILIES = {'MicrosoftYaHei': 'Microsoft YaHei', 'SimSun': 'SimSun', 'SimHei': 'SimHei',
            'ArialMT': 'Arial', 'Calibri': 'Calibri', 'TimesNewRomanPSMT': 'Times New Roman'}


_DISABLED = frozenset("""
    stroke syntheticBold syntheticItalic baselineShift characterRotation
    ruby enableWariChu mojiZume jiDori stylisticSets swash fractions kana italics
    connectionForms alternateLigatures altligature contextualLigatures stylisticAlternates
    oldStyle ordinals ornaments proportionalMetrics titling justificationAlternates
    diacXOffset diacYOffset tcyLeftRight tcyUpDown
""".split())
_DEFAULTS = dict(horizontalScale=100, verticalScale=100, baseline='normal', fontCaps='normal',
                 otbaseline='normal', figureStyle='normal', strikethrough='strikethroughOff',
                 underline='underlineOff', leftAki=-1, rightAki=-1,
                 dirOverride='dirOverrideDefault', japaneseAlternate='defaultForm', ligature=True)
_PASSTHROUGH = frozenset("""
    _obj autoLeading baselineDirection color diacVPos digitSet fill fillFirst fillOverPrint
    fontAvailable fontName fontPostScriptName fontScript fontStyleName fontTechnology gridAlignment
    impliedBaselineShift impliedFontSize impliedLeading kashidas leading lineCap lineDashoffset lineJoin lineWidth
    markYDistFromBaseline miterLimit noBreak size strokeColor strokeOverPrint styleSheetHasParent
    textLanguage underlineOffset wariChuCount wariChuJustification wariChuLineGap wariChuOrphan
    wariChuScale wariChuWidow
""".split())
_SUPPORTED_CHARS = r'[ -~\u3000-\u303f\u3400-\u9fff\uff01-\uff60\U00020000-\U000323af]*'
_ANCHOR = {'left': 0, 'center': .5, 'right': 1}


@dataclass(frozen=True)
class PointStyle:
    font: str
    size: float
    leading: float
    tracking: float
    locale: str
    color: tuple
    kern_mode: str


@dataclass(frozen=True)
class PointLine:
    shape: dict
    colors: tuple
    align: str
    baseline: float


@dataclass(frozen=True)
class PointPlan:
    x: float
    lines: tuple


@dataclass(frozen=True)
class BoxParagraph:
    shape: dict | None
    colors: tuple
    space_before: float
    space_after: float
    empty_height: float
    max_size: float


@dataclass(frozen=True)
class BoxPlan:
    left: float
    top: float
    width: float
    height: float
    paragraphs: tuple


def _box_edge(value, density):
    if type(value) in (int, float) and math.isfinite(value):
        return float(value) * density
    if isinstance(value, dict) and value.get('_unit') in ('pixelsUnit', 'pointsUnit'):
        amount = value.get('_value')
        if type(amount) in (int, float) and math.isfinite(amount):
            return float(amount) * (density if value['_unit'] == 'pointsUnit' else 1.0)
    return None


def _value(mapping, key):
    field = mapping.get(key)
    return field.get('_value') if isinstance(field, dict) else field


def _pixels(field, density):
    if isinstance(field, dict) and field.get('_unit') in ('pixelsUnit', 'pointsUnit'):
        size = field.get('_value')
        if type(size) in (int, float):
            return size * (density if field['_unit'] == 'pointsUnit' else 1)
    return 0


def _uniform(raw, key):
    try:
        runs = [_resolve(row[key]) for row in raw[key+'Range']]
    except ValueError:
        return {}
    return runs[0] if runs and all(run == runs[0] for run in runs) else {}


def _identity(transform):
    return isinstance(transform, dict) and all(
        transform.get(k, v) == v for k, v in dict(xx=1, yy=1, xy=0, yx=0, tx=0, ty=0).items())


def _text_source(model, characters, *, allow_box=False):
    canvas = model['canvas']
    if model['schema'] != 1 or (canvas['mode'], canvas['depth'], canvas['profile']) != ('RGB', 8, 'sRGB IEC61966-2.1'):
        return None
    raw = model['layer']['text']
    lines = raw['textKey'].split('\r')
    limit = 256 if allow_box else 96
    if (len(lines) > limit or not any(line.strip() for line in lines) or
            any(len(line) > 2048 or not re.fullmatch(characters, line) for line in lines)):
        return None
    shapes = raw.get('textShape', [])
    if (not isinstance(shapes, list) or len(shapes) != 1 or not isinstance(shapes[0], dict) or
            _value(raw, 'orientation') != 'horizontal' or
            _value(shapes[0], 'orientation') not in (None, 'horizontal') or
            _value(raw, 'textGridding') not in (None, 'none') or
            shapes[0].get('columnCount', 1) != 1 or shapes[0].get('rowCount', 1) != 1 or
            not _identity(shapes[0].get('transform', {})) or not _identity(raw.get('transform', {})) or
            any(shapes[0].get('base', {}).get(k, 0) for k in ('horizontal', 'vertical')) or
            _value(raw.get('warp', {}), 'warpStyle') not in (None, 'warpNone')):
        return None
    kind = _value(shapes[0], 'char')
    if kind != 'paint' and not (allow_box and kind == 'box'):
        return None
    point = raw.get('textClickPoint', {})
    if any(point.get(k, {}).get('_unit') != 'percentUnit' for k in ('horizontal', 'vertical')):
        return None
    x = canvas['width']*_value(point, 'horizontal')/100
    y = canvas['height']*_value(point, 'vertical')/100
    if not (math.isfinite(x) and math.isfinite(y)):
        return None
    box = None
    if kind == 'box':
        rect = shapes[0].get('bounds')
        if not isinstance(rect, dict):
            return None
        density = canvas['resolution']/72
        edges = [_box_edge(rect.get(k), density) for k in ('left', 'top', 'right', 'bottom')]
        if any(edge is None for edge in edges):
            return None
        l, t, r, b = edges
        bw, bh = r - l, b - t
        if not (1 <= bw <= 100000 and 1 <= bh <= 100000):
            return None
        box = (x + l, y + t, bw, bh)
    return canvas, raw, lines, x, y, box


def _point_source(model, characters):
    source = _text_source(model, characters, allow_box=False)
    return source[:5] if source else None


def _simple_layout(model):
    source = _point_source(model, r'[ -~\u3000-\u303f\u3400-\u9fff\uff01-\uff60]*')
    if not source:
        return None
    canvas, raw, lines, x, y = source
    if raw.get('kerningRange'):
        return None
    style, paragraph = _uniform(raw, 'textStyle'), _uniform(raw, 'paragraphStyle')
    family = FAMILIES.get(style.get('fontPostScriptName'))
    if not family or style.get('fontAvailable') is not True or style.get('fill') is not True:
        return None
    if not _simple_style(style) or _value(style, 'tracking') or _value(style, 'autoKern') != 'metricsKern':
        return None
    align = _value(paragraph, 'align')
    if (align not in ('left', 'center', 'right') or _value(paragraph, 'directionType') != 'dirLeftToRight' or
            any(_value(paragraph, k) for k in ('firstLineIndent','startIndent','endIndent','spaceBefore','spaceAfter','hangingRoman'))):
        return None
    density = canvas['resolution']/72
    size = _pixels(style.get('size'), density)
    leading = (size * paragraph.get('autoLeadingPercentage', 0) if style.get('autoLeading')
               else _pixels(style.get('leading'), density))
    color = style.get('color', {})
    rgb = [color.get(k) for k in ('red', 'grain', 'blue')]
    if (size <= 0 or len(lines) > 1 and leading <= 0 or color.get('_obj') != 'RGBColor' or
            any(type(v) not in (int, float) or not 0 <= v <= 255.001 for v in rgb)):
        return None
    return (lines, family, size/100, leading, align, rgb, x, y)


def _simple_style(style):
    # Unknown typography fields require the host composer, even if another
    # run in the same layer can be rendered locally.
    return (not any(_value(style, key) for key in _DISABLED) and
            all(_value(style, key) in (None, val) for key, val in _DEFAULTS.items()) and
            not (style.keys() - _PASSTHROUGH - _DEFAULTS.keys() - _DISABLED - {'tracking', 'autoKern'}))


def _resolve(style, base=None):
    ancestors = []
    while isinstance(style, dict) and len(ancestors) < 32:
        ancestors.append(style)
        style = style.get('baseParentStyle')
    if style is not None:
        raise ValueError('Invalid inherited text style')
    result = dict(base or {})
    for ancestor in reversed(ancestors):
        result.update(ancestor)
    result.pop('baseParentStyle', None)
    return result


def _ranges(raw, field, offsets):
    rows = raw[field+'Range']
    if not rows or len(rows) > 1024:
        raise ValueError('Invalid text range count')
    base = _resolve(rows[0][field].get('baseParentStyle', {}))
    limit = max(offsets)
    end = 0
    for row in rows:
        lo, hi = row['from'], row['to']
        if lo != end or hi <= lo or lo not in offsets or hi not in offsets:
            raise ValueError('Invalid UTF-16 text range')
        yield lo, hi, _resolve(row[field], base)
        end = hi
    if end < limit - 1:
        raise ValueError('Incomplete text range')


def _read_style(style, paragraph, density):
    font = style.get('fontPostScriptName')
    if (not isinstance(font, str) or not font or not len(font) <= 128 or
            style.get('fontAvailable') is not True or style.get('fill') is not True or not _simple_style(style)):
        raise ValueError('Unsupported point text style')
    size = _pixels(style.get('size'), density)
    leading = (size * paragraph.get('autoLeadingPercentage', 0) if style.get('autoLeading')
               else _pixels(style.get('leading'), density))
    tracking = _value(style, 'tracking')
    tracking = 0 if tracking is None else tracking
    kerning = _value(style, 'autoKern') or 'metricsKern'
    locale = {None: 'zh-CN', 'chineseLanguage': 'zh-CN', 'englishLanguage': 'en-US',
              'japaneseLanguage': 'zh-CN', 'koreanLanguage': 'zh-CN'}.get(_value(style, 'textLanguage'))
    color = style.get('color', {})
    rgb = tuple(color.get(k) for k in ('red', 'grain', 'blue'))
    if (not 0 < size <= 8192 or not 0 <= leading <= 16384 or
            type(tracking) not in (int, float) or not -1000 <= tracking <= 1000 or
            not locale or kerning not in ('metricsKern', 'manual') or color.get('_obj') != 'RGBColor' or
            any(type(v) not in (int, float) or not 0 <= v <= 255.001 for v in rgb)):
        raise ValueError('Unsupported point text metrics')
    return PointStyle(font, size, leading, tracking, locale, rgb, kerning)


def _manual_pairs(raw, character_offsets):
    text = raw['textKey']
    offset_to_character = {offset: index for index, offset in enumerate(character_offsets)}
    result = {}
    end = 0
    for row in raw.get('kerningRange', []):
        lo, hi, kern = row['from'], row['to'], row['kerning']
        if (row.get('_obj') != 'kerningRange' or type(lo) is not int or type(hi) is not int or
                not end <= lo < hi or lo not in offset_to_character or hi not in offset_to_character or
                type(kern) is not int or not -1000 <= kern <= 1000):
            raise ValueError('Invalid manual pair range')
        # Photoshop stores the pair on the left character, including an explicit zero.
        for pos in range(offset_to_character[lo], offset_to_character[hi]):
            pair = text[pos:pos+2]
            if len(pair) != 2 or '\r' in pair or any(ord(c) > 0xffff for c in pair):
                raise ValueError('Unsupported manual spacing boundary')
            result[character_offsets[pos]] = kern
        end = hi
    return result


def _native_layout(model):
    source = _text_source(model, _SUPPORTED_CHARS, allow_box=True)
    if not source:
        return None
    canvas, raw, lines, x, y, box = source
    text = raw['textKey']
    character_offsets = [0]
    for character in text:
        character_offsets.append(character_offsets[-1] + (2 if ord(character) > 0xffff else 1))
    length = character_offsets[-1]
    if not 0 < length <= 20000:
        return None
    offsets = set(character_offsets) | {length+1}
    pairs = _manual_pairs(raw, character_offsets)
    styles = list(_ranges(raw, 'textStyle', offsets))
    paragraphs = list(_ranges(raw, 'paragraphStyle', offsets))
    density = canvas['resolution']/72
    result = []
    char_start = 0
    previous_leading = 0
    for index, line in enumerate(lines):
        start = character_offsets[char_start]
        stop = character_offsets[char_start+len(line)]
        if stop-start > 2048:
            return None
        char_start += len(line)+1
        anchor = min(start, length-1)
        paragraph = next(style for lo, hi, style in paragraphs if lo <= anchor < hi)
        if any(style != paragraph for lo, hi, style in paragraphs if lo < stop and hi > start):
            return None
        align = _value(paragraph, 'align') or 'left'
        leading_mode = _value(paragraph, 'leadingType')
        forbidden_para = ('firstLineIndent', 'startIndent', 'endIndent', 'hangingRoman') if box else (
            'firstLineIndent', 'startIndent', 'endIndent', 'spaceBefore', 'spaceAfter', 'hangingRoman')
        if (align not in _ANCHOR or _value(paragraph, 'directionType') not in (None, 'dirLeftToRight') or
                leading_mode not in (None, 'leadingAbove', 'leadingBelow') or
                _value(paragraph, 'burasagari') not in (None, 'burasagariNone') or
                _value(paragraph, 'mojiKumiName') not in (None, '', 'Photoshop6MojiKumiNone', 'Photoshop6MojiKumiSet2') or
                any(_value(paragraph, k) for k in forbidden_para)):
            return None
        space_before = _pixels(paragraph.get('spaceBefore'), density) if box else 0.0
        space_after = _pixels(paragraph.get('spaceAfter'), density) if box else 0.0
        if space_before < 0 or space_after < 0:
            return None
        runs, colors, leading, sizes = [], [], [], []
        line_pairs = [[position-start, value] for position, value in pairs.items() if start <= position < stop]
        manual_style = None
        for lo, hi, style in styles:
            first, last = max(start, lo), min(stop, hi)
            if first >= last:
                if not line and lo <= anchor < hi:
                    shaped = _read_style(style, paragraph, density)
                    leading.append(shaped.leading)
                    sizes.append(shaped.size)
                continue
            shaped = _read_style(style, paragraph, density)
            leading.append(shaped.leading)
            sizes.append(shaped.size)
            manual = shaped.kern_mode == 'manual'
            if (manual or line_pairs) and any((offset in pairs) != manual for offset in range(first, last)):
                return None
            if line_pairs:
                physical_style = (shaped.font, style.get('fontStyleName'), shaped.size, shaped.leading,
                                  shaped.tracking, shaped.locale, shaped.color)
                if manual_style is not None and physical_style != manual_style:
                    return None
                manual_style = physical_style
            run = {'from': first-start, 'to': last-start, 'font': shaped.font,
                   'size': shaped.size, 'tracking': shaped.tracking, 'locale': shaped.locale}
            if (runs and colors[-1] == shaped.color and
                    all(run[key] == runs[-1][key] for key in ('font','size','tracking','locale'))):
                runs[-1]['to'] = run['to']
            else:
                runs.append(run)
                colors.append(shaped.color)
        if not leading or (len(lines) > 1 and min(leading) <= 0):
            return None
        line_leading = max(leading)
        max_size = max(sizes) if sizes else 0.0
        if box:
            if line_leading <= 0:
                line_leading = max_size * 1.2
            if line_leading <= 0:
                return None
            if line.strip():
                shape = {'text': line, 'runs': runs, 'kerns': line_pairs,
                         'width': box[2], 'align': align, 'leading': line_leading}
                result.append(BoxParagraph(shape, tuple(colors), space_before, space_after, line_leading, max_size))
            else:
                result.append(BoxParagraph(None, (), space_before, space_after, line_leading, max_size))
        else:
            if index:
                y += previous_leading if leading_mode == 'leadingBelow' else line_leading
            previous_leading = line_leading
            if line.strip():
                result.append(PointLine({'text': line, 'runs': runs, 'kerns': line_pairs}, tuple(colors), align, y))
    if box:
        return BoxPlan(box[0], box[1], box[2], box[3], tuple(result))
    return PointPlan(x, tuple(result))


def layout(model, *, extended=None):
    use_native = os.environ.get('PX_MENU_DIRECTWRITE_POINT_TRIAL', '1') != '0' if extended is None else extended
    if use_native:
        try:
            plan = _native_layout(model)
        except (KeyError, StopIteration, TypeError, ValueError, OverflowError):
            plan = None
        if plan is not None or extended is True:
            return plan
    return _simple_layout(model)


def _render_simple(model, plan, path, previous, progress):
    lines, family, scale, leading, align, rgb, x, y = plan
    unique = list(dict.fromkeys(line for line in lines if line.strip()))
    if progress:
        progress('正在生成文字轮廓')
    try:
        outlines = _glyphs(unique, text_family=family)
    except (OSError, ValueError):
        return None
    if outlines is None:
        return None
    glyphs = dict(zip(unique, outlines, strict=True))
    ink, commands = [], [_color(rgb)]
    for index, line in enumerate(lines):
        if line in glyphs:
            shape = glyphs[line]
            gx, gy, width, height = shape['bounds']
            dx = x - shape['advance']*scale*_ANCHOR[align]
            dy = y + index*leading - shape['baseline']*scale
            ink.append((dx+gx*scale, dy+gy*scale, dx+(gx+width)*scale, dy+(gy+height)*scale))
            commands.extend((_op('q',scale,0,0,scale,dx,dy,'cm'),shape['path'],'Q'))
        if progress:
            progress(f'文字已排版 {index+1}/{len(lines)} 行')
    return _save_pdf(model, ink, commands, path, previous)


def _render_points(model, plan, path, previous, progress, directory):
    if progress:
        progress('正在生成文字轮廓')
    outlines = _point_glyphs([line.shape for line in plan.lines], directory)
    if outlines is None:
        return None
    ink, commands = [], []
    for index, (line, outline) in enumerate(zip(plan.lines, outlines, strict=True)):
        gx, gy, width, height = outline['bounds']
        dx = plan.x - outline['advance']*_ANCHOR[line.align]
        dy = line.baseline - outline['baseline']
        ink.append((dx+gx, dy+gy, dx+gx+width, dy+gy+height))
        commands.append(_op('q',1,0,0,1,dx,dy,'cm'))
        for run in outline['runs']:
            commands.extend((_color(line.colors[run['run']]), run['path']))
        commands.append('Q')
        if progress:
            progress(f'文字已排版 {index+1}/{len(plan.lines)} 行')
    return _save_pdf(model, ink, commands, path, previous)


def _render_box(model, plan, path, previous, progress, directory):
    if progress:
        progress('正在生成段落文字轮廓')
    shapes = [para.shape for para in plan.paragraphs if para.shape is not None]
    if not shapes:
        return None
    outlines = _point_glyphs(shapes, directory)
    if outlines is None:
        return None
    ink, commands = [], []
    y_cursor = 0.0
    prev_after = 0.0
    max_size = 0.0
    outline_iter = iter(outlines)
    for index, para in enumerate(plan.paragraphs):
        if index:
            y_cursor += prev_after + para.space_before
        max_size = max(max_size, para.max_size)
        if para.shape is None:
            y_cursor += para.empty_height
        else:
            outline = next(outline_iter)
            gx, gy, width, height = outline['bounds']
            dx = plan.left
            dy = plan.top + y_cursor
            # Advance height includes line spacing. The painted glyphs must
            # still fit, even when the last line has unused leading.
            if (gx < -0.001 or gx + width > plan.width + 0.001 or
                    y_cursor + gy < -0.001 or y_cursor + gy + height > plan.height + 0.001):
                return None
            ink.append((dx + gx, dy + gy, dx + gx + width, dy + gy + height))
            commands.append(_op('q', 1, 0, 0, 1, dx, dy, 'cm'))
            for run in outline['runs']:
                commands.extend((_color(para.colors[run['run']]), run['path']))
            commands.append('Q')
            y_cursor += outline['height']
        prev_after = para.space_after
        if progress:
            progress(f'文字已排版 {index+1}/{len(plan.paragraphs)} 段')
    if not ink or y_cursor > plan.height + max_size * 0.4:
        return None
    return _save_pdf(model, ink, commands, path, previous)


def render(model, plan, path, previous=None, progress=None, *, directory=None):
    if isinstance(plan, BoxPlan):
        return _render_box(model, plan, path, previous, progress, directory)
    if isinstance(plan, PointPlan):
        bounds = _render_points(model, plan, path, previous, progress, directory)
        if bounds is not None:
            return bounds
        plan = _simple_layout(model)
        if plan is None:
            return None
    return _render_simple(model, plan, path, previous, progress)


def _save_pdf(model, ink, commands, path, previous):
    canvas = model['canvas']
    left, top, right, bottom = bounds = [max(0,math.floor(min(v[0] for v in ink))-2),
        max(0,math.floor(min(v[1] for v in ink))-2), min(round(canvas['width']),math.ceil(max(v[2] for v in ink))+2),
        min(round(canvas['height']),math.ceil(max(v[3] for v in ink))+2)]
    if right-left < 2 or bottom-top < 2:
        return None
    if previous and previous[0]<=left and previous[1]<=top and previous[2]>=right and previous[3]>=bottom:
        left, top, right, bottom = bounds = previous
    page_bounds(bounds, canvas)
    density = canvas['resolution']/72
    commands.insert(0,_op(1/density,0,0,-1/density,-left/density,bottom/density,'cm'))
    writer = PdfWriter()
    page = writer.add_blank_page((right-left)/density,(bottom-top)/density)
    content = DecodedStreamObject()
    content.set_data('\n'.join(commands).encode('ascii'))
    page[NameObject('/Contents')] = writer._add_object(content.flate_encode())
    buffer = BytesIO()
    writer.write(buffer)
    if buffer.tell() > 16777216:
        return None
    with path.open('xb') as output:
        output.write(buffer.getbuffer())
    return bounds
