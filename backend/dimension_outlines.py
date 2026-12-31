"""Outlines for compact dimension labels. All coordinates are in em units."""
from ctypes import (POINTER, Structure, WinDLL, byref, c_int, c_short, c_ushort,
                    c_uint, c_void_p, c_wchar_p, create_string_buffer, create_unicode_buffer)
from functools import lru_cache
import struct


class _Metrics(Structure):
    _fields_ = [('width', c_uint), ('height', c_uint), ('x', c_int), ('y', c_int),
                ('advance', c_short), ('dy', c_short)]


def _contours(data):
    # GGO_BEZIER returns TTPOLYGONHEADERs and line or cubic TTPOLYCURVEs.
    def point(at):
        x, y = struct.unpack_from('<ii', data, at)
        return [round(x / (65536 * 2048), 6), round(-y / (65536 * 2048), 6)]
    result = []
    start = 0
    while start < len(data):
        length, kind = struct.unpack_from('<II', data, start)
        end = start + length
        if kind != 24 or length < 16 or end > len(data):
            raise ValueError('Invalid font contour')
        path = [point(start + 8)]
        offset = start + 16
        while offset < end:
            primitive, n = struct.unpack_from('<HH', data, offset)
            offset += 4
            if primitive not in (1, 3) or not n or n % primitive or offset + 8 * n > end:
                raise ValueError('Unsupported font primitive')
            for i in range(0, n, primitive):
                # The incoming control points follow each endpoint.
                end_point = point(offset + (i + primitive - 1) * 8)
                if primitive == 3:
                    end_point += point(offset + i * 8) + point(offset + (i + 1) * 8)
                path.append(end_point)
            offset += n * 8
        if len(path) > 1:
            result.append(path)
        start = end
    return result


@lru_cache(maxsize=256)
def _glyph(char, bold):
    gdi = WinDLL('gdi32')
    gdi.CreateCompatibleDC.argtypes = [c_void_p]
    gdi.CreateCompatibleDC.restype = c_void_p
    gdi.CreateFontW.argtypes = [c_int] * 13 + [c_wchar_p]
    gdi.CreateFontW.restype = c_void_p
    gdi.SelectObject.argtypes = [c_void_p, c_void_p]
    gdi.SelectObject.restype = c_void_p
    gdi.DeleteDC.argtypes = gdi.DeleteObject.argtypes = [c_void_p]
    gdi.GetGlyphOutlineW.argtypes = [c_void_p, c_uint, c_uint, POINTER(_Metrics), c_uint,
                                     c_void_p, c_void_p]
    gdi.GetGlyphOutlineW.restype = c_uint
    gdi.GetTextFaceW.argtypes = [c_void_p, c_int, c_wchar_p]
    gdi.GetGlyphIndicesW.argtypes = [c_void_p, c_wchar_p, c_int, c_void_p, c_uint]
    dc = gdi.CreateCompatibleDC(None)
    if not dc:
        raise OSError('No font context')
    font = previous = None
    try:
        font = gdi.CreateFontW(-2048, 0, 0, 0, 700 if bold else 400, 0, 0, 0, 1,
                               0, 0, 0, 0, 'Microsoft YaHei')
        previous = gdi.SelectObject(dc, font) if font else None
        name = create_unicode_buffer(64)
        idx = c_ushort()
        if (not previous or not gdi.GetTextFaceW(dc, len(name), name)
                or name.value not in ('Microsoft YaHei', '微软雅黑')
                or gdi.GetGlyphIndicesW(dc, char, 1, byref(idx), 1) != 1 or idx.value == 65535):
            raise ValueError('Font unavailable')
        metrics = _Metrics()
        matrix = (c_int * 4)(65536, 0, 0, 65536)
        flags = 3 | 0x100  # GGO_BEZIER | GGO_UNHINTED
        size = gdi.GetGlyphOutlineW(dc, ord(char), flags, byref(metrics), 0, None, matrix)
        if size > 65536 or metrics.advance <= 0 or (not size and not char.isspace()):
            raise ValueError('Unsupported glyph')
        buf = create_string_buffer(size)
        if size and gdi.GetGlyphOutlineW(dc, ord(char), flags, byref(metrics), size, buf, matrix) != size:
            raise ValueError('Glyph changed')
        return [round(metrics.advance / 2048, 6), _contours(buf.raw)]
    finally:
        if previous:
            gdi.SelectObject(dc, previous)
        if font:
            gdi.DeleteObject(font)
        gdi.DeleteDC(dc)


def label_outlines(items):
    """Fall back to live type for unsupported fonts, shaping and large label sets."""
    result = {}
    total = 0
    for item in items:
        text = item['text']
        if item.get('font_ps', 'MicrosoftYaHei') != 'MicrosoftYaHei' or len(text) > 32:
            return None
        bold = item.get('text_bold', False)
        for char in text:
            if not (' ' <= char <= '~' or char in 'Ø⌀°±×²³µΦφ㎜㎝' or '\u4e00' <= char <= '\u9fff'):
                return None
            key = ('b' if bold else 'r') + char
            if key not in result:
                if len(result) >= 96:
                    return None
                result[key] = _glyph(char, bold)
            total += sum(map(len, result[key][1]))
            if total > 150000:
                return None
    return result
