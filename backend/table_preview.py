"""Translate the fixed table painter's operators into native path draws."""
from dataclasses import dataclass, replace
import math
import re


_NUMBER = re.compile(r"[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)")
_OPERANDS = {
    'q': 0, 'Q': 0, 'm': 2, 'l': 2, 'c': 6, 'h': 0, 're': 4,
    'g': 1, 'G': 1, 'rg': 3, 'RG': 3, 'w': 1, 'cm': 6,
    'f': 0, 'f*': 0, 'S': 0, 'W': 0, 'n': 0, 'Do': 1,
}
_FORM_OPERATORS = {'m', 'l', 'c', 'h', 'f', 'f*'}
_LIMIT = 1 << 18


def _operators(source, *, form=False):
    args = []
    for token in source.split():
        if token in _OPERANDS:
            if len(args) != _OPERANDS[token] or (form and token not in _FORM_OPERATORS):
                raise ValueError('无法核对表格预览绘图指令')
            if token == 'Do':
                if not isinstance(args[0], str):
                    raise ValueError('无法核对表格预览字形引用')
            elif any(isinstance(value, str) for value in args):
                raise ValueError('无法核对表格预览坐标')
            yield token, args
            args = []
        elif len(args) == 6:
            raise ValueError('无法核对表格预览绘图指令')
        elif _NUMBER.fullmatch(token):
            value = float(token)
            if not math.isfinite(value) or abs(value) > 1e6:
                raise ValueError('表格预览坐标超出范围')
            args.append(value)
        elif re.fullmatch(r'/C[0-9]{1,5}', token):
            args.append(token)
        else:
            raise ValueError('无法核对表格预览绘图指令')
    if args:
        raise ValueError('表格预览绘图指令不完整')


@dataclass(frozen=True)
class _State:
    transform: tuple = (1., 0., 0.)
    clip: tuple = ()
    fill: tuple = (0., 0., 0.)
    stroke: tuple = (0., 0., 0.)
    width: float = 1.


class _Drawing:
    def __init__(self):
        self.paths = []
        self.index = {}
        self.draws = []
        self.operations = 0

    def path(self, commands, alternate=False):
        if not commands or commands[0][0] not in ('m', 're'):
            raise ValueError('表格预览路径缺少起点')
        key = (alternate, tuple(commands))
        if key not in self.index:
            self.index[key] = len(self.paths)
            self.paths.append({'alternate': alternate, 'segments': key[1]})
        return self.index[key]

    def emit(self, path, state, stroke=False):
        self.draws.append({'path': path, 'at': state.transform, 'clip': state.clip,
                           'color': state.stroke if stroke else state.fill,
                           'width': state.width if stroke else 0.})

    def walk(self, operators, state, forms=None):
        stack, path = [], []
        clip = False
        for name, args in operators:
            self.operations += 1
            if self.operations > _LIMIT:
                raise ValueError('表格预览绘图指令超出范围')
            if name in ('m', 'l', 'c', 'h', 're'):
                path.append((name, *args))
            elif name in ('f', 'f*', 'S'):
                if clip:
                    raise ValueError('表格预览包含未经核对的裁切绘图组合')
                self.emit(self.path(path, name == 'f*'), state, name == 'S')
                path = []
            elif name == 'W' and path and not clip:
                clip = True
            elif name == 'n' and clip:
                state = replace(state, clip=(*state.clip, (self.path(path), state.transform)))
                path, clip = [], False
            elif path or clip:
                raise ValueError('表格预览路径未结束')
            elif name == 'q' and len(stack) < 8:
                stack.append(state)
            elif name == 'Q' and stack:
                state = stack.pop()
            elif name in ('g', 'rg', 'G', 'RG') and all(0 <= value <= 1 for value in args):
                color = tuple(args if len(args) == 3 else args * 3)
                state = replace(state, **{'fill' if name.islower() else 'stroke': color})
            elif name == 'w' and args[0] > 0:
                state = replace(state, width=args[0])
            elif name == 'cm':
                scale, shear_x, shear_y, vertical, x, y = args
                if scale <= 0 or vertical != scale or shear_x or shear_y:
                    raise ValueError('表格预览包含不受支持的几何变换')
                a, tx, ty = state.transform
                state = replace(state, transform=(a*scale, tx+a*x, ty+a*y))
            elif name == 'Do' and forms is not None and args[0] in forms:
                geometry, bounds = forms[args[0]]
                x, y, right, bottom = (round(v, 4) for v in bounds)
                clip_id = self.path([('re', x, y, round(right-x, 4), round(bottom-y, 4))])
                form_state = replace(state, clip=(*state.clip, (clip_id, state.transform)))
                self.walk(geometry, form_state)
            else:
                raise ValueError('无法核对表格预览绘图指令')
        if stack or path or clip:
            raise ValueError('表格预览绘图指令未结束')


def native_drawing(layout):
    """Use the same glyph paths and paint order as the committed PDF page."""
    drawing = _Drawing()
    # The first PDF operation converts document pixels to a bottom-left page.
    # The native table canvas already uses top-left document pixels.
    forms = {form.name: (tuple(_operators(form.path, form=True)), form.bounds) for form in layout.forms}
    drawing.walk(_operators(' '.join(layout.commands[1:])), _State(), forms)
    return {'paths': drawing.paths, 'draws': drawing.draws}
