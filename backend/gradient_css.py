"""Convert CSS gradient text and the editor's RGB gradient stops."""

from bisect import bisect_left, bisect_right
import colorsys
import math
import re

from .shape_paint import number, paint


_NUMBER = r'[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?'
_ANGLE = re.compile(rf'({_NUMBER})(deg|grad|rad|turn)', re.I)
_POSITION = re.compile(rf'({_NUMBER})(%|px)?', re.I)
_STOP = re.compile(r'^(#[a-f0-9]+|[a-z]+(?:\([^()]*\))?)(?:\s+(.*))?$', re.I)
_INTERPOLATION = {'srgb': 'classic', 'srgb-linear': 'linear', 'oklab': 'perceptual'}
_CSS_INTERPOLATION = {method: space for space, method in _INTERPOLATION.items()}
_DIRECTIONS = {'top': 0, 'right': 90, 'bottom': 180, 'left': 270}

_CSS_COLORS = {
    'aliceblue': 'f0f8ff',
    'antiquewhite': 'faebd7',
    'aqua': '00ffff',
    'aquamarine': '7fffd4',
    'azure': 'f0ffff',
    'beige': 'f5f5dc',
    'bisque': 'ffe4c4',
    'black': '000000',
    'blanchedalmond': 'ffebcd',
    'blue': '0000ff',
    'blueviolet': '8a2be2',
    'brown': 'a52a2a',
    'burlywood': 'deb887',
    'cadetblue': '5f9ea0',
    'chartreuse': '7fff00',
    'chocolate': 'd2691e',
    'coral': 'ff7f50',
    'cornflowerblue': '6495ed',
    'cornsilk': 'fff8dc',
    'crimson': 'dc143c',
    'cyan': '00ffff',
    'darkblue': '00008b',
    'darkcyan': '008b8b',
    'darkgoldenrod': 'b8860b',
    'darkgray': 'a9a9a9',
    'darkgreen': '006400',
    'darkgrey': 'a9a9a9',
    'darkkhaki': 'bdb76b',
    'darkmagenta': '8b008b',
    'darkolivegreen': '556b2f',
    'darkorange': 'ff8c00',
    'darkorchid': '9932cc',
    'darkred': '8b0000',
    'darksalmon': 'e9967a',
    'darkseagreen': '8fbc8f',
    'darkslateblue': '483d8b',
    'darkslategray': '2f4f4f',
    'darkslategrey': '2f4f4f',
    'darkturquoise': '00ced1',
    'darkviolet': '9400d3',
    'deeppink': 'ff1493',
    'deepskyblue': '00bfff',
    'dimgray': '696969',
    'dimgrey': '696969',
    'dodgerblue': '1e90ff',
    'firebrick': 'b22222',
    'floralwhite': 'fffaf0',
    'forestgreen': '228b22',
    'fuchsia': 'ff00ff',
    'gainsboro': 'dcdcdc',
    'ghostwhite': 'f8f8ff',
    'gold': 'ffd700',
    'goldenrod': 'daa520',
    'gray': '808080',
    'green': '008000',
    'greenyellow': 'adff2f',
    'grey': '808080',
    'honeydew': 'f0fff0',
    'hotpink': 'ff69b4',
    'indianred': 'cd5c5c',
    'indigo': '4b0082',
    'ivory': 'fffff0',
    'khaki': 'f0e68c',
    'lavender': 'e6e6fa',
    'lavenderblush': 'fff0f5',
    'lawngreen': '7cfc00',
    'lemonchiffon': 'fffacd',
    'lightblue': 'add8e6',
    'lightcoral': 'f08080',
    'lightcyan': 'e0ffff',
    'lightgoldenrodyellow': 'fafad2',
    'lightgray': 'd3d3d3',
    'lightgreen': '90ee90',
    'lightgrey': 'd3d3d3',
    'lightpink': 'ffb6c1',
    'lightsalmon': 'ffa07a',
    'lightseagreen': '20b2aa',
    'lightskyblue': '87cefa',
    'lightslategray': '778899',
    'lightslategrey': '778899',
    'lightsteelblue': 'b0c4de',
    'lightyellow': 'ffffe0',
    'lime': '00ff00',
    'limegreen': '32cd32',
    'linen': 'faf0e6',
    'magenta': 'ff00ff',
    'maroon': '800000',
    'mediumaquamarine': '66cdaa',
    'mediumblue': '0000cd',
    'mediumorchid': 'ba55d3',
    'mediumpurple': '9370db',
    'mediumseagreen': '3cb371',
    'mediumslateblue': '7b68ee',
    'mediumspringgreen': '00fa9a',
    'mediumturquoise': '48d1cc',
    'mediumvioletred': 'c71585',
    'midnightblue': '191970',
    'mintcream': 'f5fffa',
    'mistyrose': 'ffe4e1',
    'moccasin': 'ffe4b5',
    'navajowhite': 'ffdead',
    'navy': '000080',
    'oldlace': 'fdf5e6',
    'olive': '808000',
    'olivedrab': '6b8e23',
    'orange': 'ffa500',
    'orangered': 'ff4500',
    'orchid': 'da70d6',
    'palegoldenrod': 'eee8aa',
    'palegreen': '98fb98',
    'paleturquoise': 'afeeee',
    'palevioletred': 'db7093',
    'papayawhip': 'ffefd5',
    'peachpuff': 'ffdab9',
    'peru': 'cd853f',
    'pink': 'ffc0cb',
    'plum': 'dda0dd',
    'powderblue': 'b0e0e6',
    'purple': '800080',
    'rebeccapurple': '663399',
    'red': 'ff0000',
    'rosybrown': 'bc8f8f',
    'royalblue': '4169e1',
    'saddlebrown': '8b4513',
    'salmon': 'fa8072',
    'sandybrown': 'f4a460',
    'seagreen': '2e8b57',
    'seashell': 'fff5ee',
    'sienna': 'a0522d',
    'silver': 'c0c0c0',
    'skyblue': '87ceeb',
    'slateblue': '6a5acd',
    'slategray': '708090',
    'slategrey': '708090',
    'snow': 'fffafa',
    'springgreen': '00ff7f',
    'steelblue': '4682b4',
    'tan': 'd2b48c',
    'teal': '008080',
    'thistle': 'd8bfd8',
    'tomato': 'ff6347',
    'turquoise': '40e0d0',
    'violet': 'ee82ee',
    'wheat': 'f5deb3',
    'white': 'ffffff',
    'whitesmoke': 'f5f5f5',
    'yellow': 'ffff00',
    'yellowgreen': '9acd32',
}


def _split(arguments):
    pieces = []
    depth = start = 0
    for index, char in enumerate(arguments):
        if char == '(':
            depth += 1
        elif char == ')':
            depth -= 1
            if depth < 0:
                raise ValueError('CSS 渐变括号不匹配')
        elif char == ',' and not depth:
            pieces.append(arguments[start:index].strip())
            start = index + 1
    pieces.append(arguments[start:].strip())
    if depth or any(not piece for piece in pieces):
        raise ValueError('CSS 渐变节点不完整')
    return pieces


def _finite(text):
    value = float(text)
    if not math.isfinite(value):
        raise ValueError('CSS 渐变数值无效')
    return value


def _channel(text, alpha=False):
    maximum = 1 if alpha else 255
    percentage = text.endswith('%')
    if percentage:
        text = text[:-1]
    if not re.fullmatch(_NUMBER, text, re.I):
        raise ValueError('CSS 渐变颜色通道无效')
    value = _finite(text)
    return min(maximum, max(0, value * maximum / 100 if percentage else value))


def _rgba(text):
    if text.lower() == 'transparent':
        return (0., 0., 0., 0.)
    function = re.fullmatch(r'(rgb|rgba|hsl|hsla)\(([^()]*)\)', text, re.I)
    if function:
        mode, body = function[1].lower(), function[2].strip()
        if ',' in body:
            parts = [part.strip() for part in body.split(',')]
            values, alpha = parts[:3], parts[3:]
        else:
            body, slash, opacity = body.partition('/')
            values, alpha = body.split(), [opacity.strip()] if slash else []
        if len(values) != 3 or len(alpha) > 1:
            raise ValueError('CSS 渐变颜色通道无效')
        if mode.startswith('hsl'):
            angle = _ANGLE.fullmatch(values[0])
            if angle:
                hue = _angle(values[0], 0, 0)
            elif re.fullmatch(_NUMBER, values[0], re.I):
                hue = _finite(values[0])
            else:
                raise ValueError('CSS 渐变色相无效')
            if not all(value.endswith('%') for value in values[1:]):
                raise ValueError('CSS HSL 渐变需要百分比饱和度和明度')
            saturation, lightness = (_channel(value, True) for value in values[1:])
            rgb = [channel * 255 for channel in colorsys.hls_to_rgb((hue % 360) / 360, lightness, saturation)]
        else:
            rgb = [_channel(value) for value in values]
        return (*rgb, _channel(alpha[0], True) if alpha else 1.)
    digits = text[1:] if text.startswith('#') else _CSS_COLORS.get(text.lower(), '')
    if len(digits) in (3, 4):
        digits = ''.join(char * 2 for char in digits)
    if len(digits) not in (6, 8):
        raise ValueError('CSS 渐变颜色不受支持')
    red, green, blue = bytes.fromhex(digits[:6])
    return red, green, blue, int(digits[6:], 16) / 255 if len(digits) == 8 else 1.


def _position(value, span):
    match = _POSITION.fullmatch(value)
    if not match:
        raise ValueError('仅支持 CSS 渐变的百分比或像素位置')
    amount = _finite(match[1])
    if match[2] == '%':
        return amount / 100
    if match[2] == 'px' and span:
        return amount / span
    if amount == 0:
        return 0.
    raise ValueError('像素位置需要已核验的渐变尺寸')


def _angle(value, width, height):
    if not value:
        return 180.
    token = _ANGLE.fullmatch(value)
    if token:
        return _finite(token[1]) * {'deg': 1, 'grad': .9, 'rad': 180 / math.pi, 'turn': 360}[token[2].lower()]
    if value in ('0', '+0', '-0'):
        return 0.
    direction = value.lower().removeprefix('to ').split()
    if value.lower().startswith('to ') and len(direction) == 1 and direction[0] in _DIRECTIONS:
        return _DIRECTIONS[direction[0]]
    names = set(direction)
    if (value.lower().startswith('to ') and len(direction) == 2 and len(names) == 2
            and names & {'left', 'right'} and names & {'top', 'bottom'} and width > 0 and height > 0):
        return math.degrees(math.atan2(height if 'right' in names else -height,
                                       width if 'top' in names else -width))
    raise ValueError('无法确定 CSS 线性渐变方向')


def _radial(header, width, height):
    if not width or not height:
        raise ValueError('CSS 径向渐变需要已核验的画布尺寸')
    size, sep, at = header.lower().partition(' at ')
    if header.lower().startswith('at '):
        size, sep, at = '', ' at ', header[3:].lower()
    center = [.5, .5]
    if sep:
        parts = at.split()
        if len(parts) != 2:
            raise ValueError('请用两个百分比或像素指定 CSS 渐变中心')
        center = [_position(part, span) for part, span in zip(parts, (width, height))]
    if any(not 0 <= value <= 1 for value in center):
        raise ValueError('CSS 径向渐变中心须位于画布内')
    tokens = size.split()
    circle = 'circle' in tokens
    tokens = [token for token in tokens if token != 'circle']
    if len(tokens) > 1 or 'ellipse' in tokens or size.split().count('circle') > 1:
        raise ValueError('Photoshop 仅能导入圆形 CSS 径向渐变')
    extent = tokens[0] if tokens else 'farthest-corner'
    distances = [(coordinate * span, (1 - coordinate) * span)
                 for coordinate, span in zip(center, (width, height))]
    if not circle and not extent.endswith('px'):
        axes = [min(axis) if extent.startswith('closest-') else max(axis) for axis in distances]
        if not math.isclose(*axes):
            raise ValueError('CSS 椭圆径向渐变无法转换成圆形渐变')
    if extent in ('closest-side', 'farthest-side'):
        flat = [distance for axis in distances for distance in axis]
        radius = (min if extent == 'closest-side' else max)(flat)
    elif extent in ('closest-corner', 'farthest-corner'):
        choose = min if extent == 'closest-corner' else max
        radius = math.hypot(*(choose(axis) for axis in distances))
    else:
        match = _POSITION.fullmatch(extent)
        if not match or match[2] != 'px':
            raise ValueError('CSS 径向渐变半径不受支持')
        radius = _finite(match[1])
    if not radius > 0:
        raise ValueError('CSS 径向渐变半径须大于零')
    return radius, center


def _resolve_positions(rows):
    if rows[0][1] is None:
        rows[0][1] = 0.
    if rows[-1][1] is None:
        rows[-1][1] = 1.
    left = 0
    for index in range(1, len(rows)):
        if rows[index][1] is None:
            continue
        first = rows[left][1]
        last = rows[index][1] = max(first, rows[index][1])
        for missing in range(left + 1, index):
            rows[missing][1] = first + (last - first) * (missing - left) / (index - left)
        left = index


def import_gradient(text, width=0., height=0.):
    """Read a CSS linear/circular radial gradient into a validated local RGB draft."""
    if not number(width, 0, 300000) or not number(height, 0, 300000) or bool(width) != bool(height):
        raise ValueError('CSS 渐变画布尺寸无效')
    if not isinstance(text, str) or not 0 < len(text) <= 8192:
        raise ValueError('CSS 渐变文本无效或超限')
    text = re.sub(r'^\s*background(?:-image)?\s*:\s*', '', text, flags=re.I)
    match = re.fullmatch(r'\s*(linear|radial)-gradient\((.+)\)\s*;?\s*', text, re.I | re.S)
    if not match:
        raise ValueError('剪贴板中没有支持的 CSS 渐变')
    style = match[1].lower()
    pieces = _split(match[2])
    header = pieces[0].lower()
    space = 'srgb'
    if ' in ' in header or header.startswith('in '):
        raw_header = ' ' + header if header.startswith('in ') else header
        header, space = (part.strip() for part in raw_header.rsplit(' in ', 1))
        if space not in _INTERPOLATION:
            raise ValueError('CSS 渐变插值空间不受支持')
        pieces.pop(0)
    elif not _STOP.fullmatch(header) or header.startswith(('circle', 'ellipse', 'closest-', 'farthest-', 'at ', 'to ')):
        pieces.pop(0)
    else:
        header = ''
    if style == 'linear':
        angle = math.remainder(90 - _angle(header, width, height), 360)
        radians = math.radians(angle)
        vector = (math.cos(radians), -math.sin(radians))
        span = abs(vector[0]) * width + abs(vector[1]) * height
        options = {'angle': angle, 'scale': 100, 'offset_x': 0., 'offset_y': 0.}
    else:
        span, center = _radial(header, width, height)
        options = {'angle': 0, 'scale': 200 * span / max(width, height),
                   'offset_x': 100 * (center[0] - .5), 'offset_y': 100 * (center[1] - .5)}
    rows = []
    for piece in pieces:
        token = _STOP.fullmatch(piece)
        if not token:
            raise ValueError('CSS 渐变色标格式不受支持')
        rgba = _rgba(token[1])
        positions = token[2].split() if token[2] else []
        if len(positions) > 2:
            raise ValueError('CSS 渐变色标位置无效')
        rows.extend([rgba, _position(pos, span)] for pos in positions)
        if not positions:
            rows.append([rgba, None])
    if not 2 <= len(rows) <= 32:
        raise ValueError('CSS 渐变需要 2 至 32 个色标')
    _resolve_positions(rows)
    lo, hi = min(0., rows[0][1]), max(1., rows[-1][1])
    if lo < 0 or hi > 1:
        if style != 'linear' or span <= 0:
            raise ValueError('超出 CSS 渐变范围的色标需要线性渐变和已核验的尺寸')
        shift = ((lo + hi) / 2 - .5) * span
        options.update(scale=(hi - lo) * 100,
                       offset_x=vector[0] * shift * 100 / width,
                       offset_y=vector[1] * shift * 100 / height)
    stops = []
    opacities = []
    for (red, green, blue, alpha), position in rows:
        location = round(4096 * (position - lo) / (hi - lo))
        stops.append({'location': location, 'midpoint': 50, 'rgb': [red, green, blue], 'source': 'userStop'})
        opacities.append({'location': location, 'midpoint': 50, 'opacity': alpha * 100})
    options.update(style=style, reverse=False, align=True)
    return paint({'kind': 'gradient', 'enabled': True, 'method': _INTERPOLATION[space],
                  'stops': stops, 'opacity_stops': opacities, 'options': options})



def _breakpoints(track):
    locations = [stop['location'] for stop in track]
    return locations + [left['location'] + (right['location'] - left['location']) *
                        min(.9999, max(.0001, right['midpoint'] / 100))
                        for left, right in zip(track, track[1:])
                        if right.get('midpoint', 50) != 50 and right['location'] > left['location']]


def _sample(track, key, location, after):
    locations = [stop['location'] for stop in track]
    index = (bisect_right if after else bisect_left)(locations, location)
    if not after and index < len(track) and locations[index] == location:
        return track[index][key]
    left, right = track[max(0, index - 1)], track[min(len(track) - 1, index)]
    if left is right:
        return left[key]
    relative = (location - left['location']) / (right['location'] - left['location'])
    middle = min(.9999, max(.0001, right.get('midpoint', 50) / 100))
    amount = relative * .5 / middle if relative <= middle else .5 + (relative - middle) * .5 / (1 - middle)
    if key == 'opacity':
        return left[key] + (right[key] - left[key]) * amount
    return [a + (b - a) * amount for a, b in zip(left[key], right[key])]


def _stops_for_css(colors, opacity, method):
    ramp = sorted(set(_breakpoints(colors) + _breakpoints(opacity)))
    if method != 'classic' and any(at not in {stop['location'] for stop in colors} for at in ramp):
        raise ValueError('当前插值方式的独立透明度或中点无法导出为 CSS')
    result = []
    for at in ramp:
        first = (_sample(colors, 'rgb', at, False), _sample(opacity, 'opacity', at, False))
        last = (_sample(colors, 'rgb', at, True), _sample(opacity, 'opacity', at, True))
        result.append((at, *first))
        if last != first:
            result.append((at, *last))
    if len(result) == 1:
        result = [(0, *result[0][1:]), (4096, *result[0][1:])]
    return result


def _format(value):
    return format(0. if abs(value) < 1e-10 else value, '.12g')


def export_gradient(value, width=0., height=0.):
    """Serialize a supported RGB draft to a standard CSS image value."""
    if not number(width, 0, 300000) or not number(height, 0, 300000) or bool(width) != bool(height):
        raise ValueError('CSS 渐变画布尺寸无效')
    value = paint(value, stroke=isinstance(value, dict) and 'width' in value)
    options = value.get('options', {})
    colors = value.get('stops', [])
    style = options.get('style')
    if style not in ('linear', 'radial') or any('rgb' not in stop for stop in colors):
        raise ValueError('CSS 复制支持 RGB 线性渐变与圆形径向渐变')
    if not {'angle', 'scale', 'offset_x', 'offset_y', 'reverse'} <= options.keys():
        raise ValueError('当前 Photoshop 渐变的几何信息不完整')
    opacity = value.get('opacity_stops') or [{'location': colors[0]['location'], 'opacity': 100.}]
    method = value.get('method', 'classic')
    stops = _stops_for_css(colors, opacity, method)
    if options['reverse']:
        stops = [(4096 - at, rgb, alpha) for at, rgb, alpha in reversed(stops)]
    scale = options['scale'] / 100
    x, y = options['offset_x'], options['offset_y']
    if style == 'radial':
        if not width or not height:
            raise ValueError('CSS 径向渐变需要已核验的画布尺寸')
        if abs(x) > 50 or abs(y) > 50:
            raise ValueError('CSS 渐变中心须位于画布内')
        header = f"circle {_format(max(width, height) * scale / 2)}px at {_format(50 + x)}% {_format(50 + y)}%"
        start, span = 0., 100.
    else:
        angle = options['angle']
        header = f'{_format((90 - angle) % 360)}deg'
        radians = math.radians(angle)
        dx, dy = math.cos(radians), -math.sin(radians)
        length = abs(dx) * width + abs(dy) * height
        if not length and (x or y):
            raise ValueError('CSS 渐变偏移需要已核验的画布尺寸')
        projected = (dx * x * width + dy * y * height) / length if length else 0.
        start, span = 50 * (1 - scale) + projected, 100 * scale
    pieces = []
    for at, rgb, alpha in stops:
        color = ' '.join(_format(channel) for channel in rgb)
        transparency = '' if alpha == 100 else f' / {_format(alpha)}%'
        pieces.append(f'rgb({color}{transparency}) {_format(start + span * at / 4096)}%')
    return f"{style}-gradient({header} in {_CSS_INTERPOLATION[method]}, {', '.join(pieces)})"
