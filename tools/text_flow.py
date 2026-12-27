"""Experimental linked-frame typesetting. Measurements are supplied by Photoshop.

Coordinates and type sizes are pixels at 72 ppi. Ranges index the original UTF-16
string, including CR paragraph breaks and tabs. Never insert display line breaks.
"""
from dataclasses import dataclass
from functools import lru_cache
from math import isfinite
from unicodedata import category


@dataclass(frozen=True)
class Frame:
    x: int
    y: int
    width: int
    lines: int


def _run_styles(story, boundaries):
    styles = story["styles"]
    resolved = {}

    def resolve(name, path=()):
        if name not in styles or name in path or len(path) >= 32:
            raise ValueError("样式不存在、循环继承或层级过深")
        if name not in resolved:
            local = dict(styles[name])
            parent = local.pop("parent", None)
            if local.keys() - {"font", "size", "color"}:
                raise ValueError("不支持的字符样式")
            resolved[name] = {**(resolve(parent, path + (name,)) if parent else {}), **local}
        return resolved[name]

    for name in styles:
        resolve(name)
    base = resolve(story["base"])
    runs = [base] * (len(boundaries) - 1)
    # Apply outer spans first, then inner spans, then explicit local overrides.
    previous = []
    for span in sorted(story.get("ranges", []), key=lambda r: (r["from"], -r["to"])):
        a, b = span["from"], span["to"]
        if a not in boundaries or b not in boundaries or a >= b:
            raise ValueError("无效的 UTF-16 选区")
        while previous and a >= previous[-1]:
            previous.pop()
        if previous and b > previous[-1]:
            raise ValueError("样式范围交叉")
        previous.append(b)
        patch = resolve(span["style"])
        for i in range(boundaries[a], boundaries[b]):
            runs[i] = {**runs[i], **patch}
    for style in runs:
        if (set(style) != {"font", "size", "color"} or not isinstance(style["font"], str)
                or not style["font"] or type(style["size"]) is not int or not 1 <= style["size"] <= story["leading"]
                or len(style["color"]) != 3 or any(type(c) is not int or not 0 <= c <= 255 for c in style["color"])):
            raise ValueError("字体、字号或颜色无效")
    return runs


def layout(story, frames, measure):
    """Return positioned native type runs, frame ranges and first overflow offset.

    measure(value, style) returns the Photoshop advance in pixels. A tab field
    remains atomic. Frames share the leading, but may have different widths.
    """
    text, step = story["text"], story["leading"]
    if not text or "\n" in text or len(text) > 4096 or type(step) is not int or step <= 0:
        raise ValueError("正文或行距无效")
    if not 1 <= len(frames) <= 64 or any(
            not isinstance(f, Frame) or type(f.lines) is not int or f.lines <= 0
            or type(f.width) not in (int, float) or not isfinite(f.width) or f.width <= 0
            or not all(type(v) in (int, float) and isfinite(v) for v in (f.x, f.y)) for f in frames):
        raise ValueError("文字框尺寸或位置无效")
    offsets = [0]
    for char in text:
        offsets.append(offsets[-1] + 1 + (ord(char) > 0xffff))
    runs = _run_styles(story, {u: i for i, u in enumerate(offsets)})
    tabs = story.get("tabs", [])
    last = 0
    for stop, alignment in tabs:
        if not last < stop <= max(f.width for f in frames) or alignment not in ("left", "center", "right"):
            raise ValueError("制表位无效")
        last = stop

    @lru_cache(maxsize=2048)
    def advance(value, font, size, color):
        # Measurements belong to this document, font set and invocation only.
        result = measure(value, dict(font=font, size=size, color=list(color)))
        if type(result) not in (int, float) or not isfinite(result) or result < 0:
            raise ValueError("文字宽度无效")
        return result

    def segments(start, end, x):
        output = []
        group = i = start
        origin = x
        while i < end:
            style = runs[i]
            if i > start and any(runs[i-1][attr] != style[attr] for attr in ("font", "size")):
                group, origin = i, x
            j = i + 1
            while j < end and runs[j] == style:
                j += 1
            metrics = style["font"], style["size"], tuple(style["color"])
            width = advance(text[i:j], *metrics)
            # Keep the native pair spacing across a colour change. Do not kern
            # across a tab, a line break or a different typeface/size.
            x = origin + (advance(text[group:j], *metrics) if i != group else width)
            output.append(dict(start=offsets[i], end=offsets[j], value=text[i:j], x=x-width, style=style))
            i = j
        return output, x

    def line(a, b):
        out, x, pos = [], 0, a
        for index, field in enumerate(text[a:b].split("\t")):
            parts, length = segments(pos, pos + len(field), 0)
            if index:
                if index > len(tabs):
                    raise ValueError("制表位不足")
                stop, alignment = tabs[index - 1]
                origin = stop - length * {"left": 0, "center": .5, "right": 1}[alignment]
                if origin < x:
                    raise ValueError("制表字段重叠")
                x = origin
            out.extend({**part, "x": part["x"] + x} for part in parts)
            x += length
            pos += len(field) + 1
        return dict(start=offsets[a], end=offsets[b], runs=out), x

    paragraphs = []
    start = 0
    for index, paragraph in enumerate(text.split("\r")):
        end = start + len(paragraph)
        options = story.get("paragraphs", {}).get(str(index), {})
        head, tail = options.get("first", 1), options.get("last", 1)
        if any(type(v) is not int or v < 1 for v in (head, tail)):
            raise ValueError("最小保留行数无效")
        paragraphs.append((start, end, head, tail, options))
        start = end + 1

    @lru_cache(maxsize=128)
    def wrap(start, end, width):
        rows = []
        tabbed = "\t" in text[start:end]
        while True:
            row, length = line(start, end)
            if length <= width:
                rows.append(row)
                break
            if tabbed:
                return None
            # Restrict breaks to word boundaries and independent CJK characters.
            choices = [i for i in range(start + 1, end)
                       if (text[i-1].isspace() or 0x2e80 <= ord(text[i-1]) <= 0x9fff)
                       and category(text[i])[0] != "M" and text[i] not in "。，、！？；：」』）"]
            lo, hi = 0, len(choices)
            while lo < hi:
                mid = (lo + hi) // 2
                if line(start, choices[mid])[1] <= width:
                    lo = mid + 1
                else:
                    hi = mid
            if not lo:
                # The next word may need a later, wider frame. Keep the legal
                # prefix instead of moving this entire paragraph with it.
                return rows or None
            split = choices[lo-1]
            rows.append(line(start, split)[0])
            start = split
        rows[-1]["end"] = offsets[min(end + 1, len(text))]
        return rows

    # A page break commits only a legal prefix. Recompose the remainder using
    # the next frame's width, keeping all ranges in the original UTF-16 space.
    indices = {u: i for i, u in enumerate(offsets)}
    placed, cursor, para = [], 0, 0
    for fi, frame in enumerate(frames):
        lines, take = [], 0
        to_para, to_cursor = para, cursor
        following = frames[fi+1:] or [frame]
        for pi in range(para, len(paragraphs)):
            begin, end, head, tail, options = paragraphs[pi]
            start = cursor if pi == para else begin
            rows = wrap(start, end, frame.width)
            if not rows:
                if not any(wrap(start, end, f.width) for f in frames[fi+1:]):
                    raise ValueError("制表字段超过文字框" if "\t" in text[start:end] else "存在无法断行的长词")
                break
            available = frame.lines - len(lines)
            partial = rows[-1]["end"] < offsets[end]
            if partial and not any(wrap(indices[rows[-1]["end"]], end, f.width) for f in following):
                raise ValueError("存在无法断行的长词")
            if partial or len(rows) > available:
                if not options.get("together"):
                    for count in range(min(available, len(rows)), (head if start == begin else 1)-1, -1):
                        rest = indices[rows[count-1]["end"]]
                        remaining = next((r for f in following if (r := wrap(rest, end, f.width))), None)
                        if remaining and len(remaining) >= tail:
                            lines.extend(rows[:count])
                            take, to_para, to_cursor = len(lines), pi, rest
                            break
                break
            lines.extend(rows)
            if not options.get("with_next") or pi == len(paragraphs)-1:
                take, to_para, to_cursor = len(lines), pi+1, min(end+1, len(text))
            if len(lines) == frame.lines:
                break
        items = []
        for line_no, row in enumerate(lines[:take], 1):
            items.extend({**r, "x": frame.x + r["x"], "y": frame.y + step * line_no} for r in row["runs"])
        placed.append(dict(start=offsets[cursor], end=offsets[to_cursor], runs=items))
        para, cursor = to_para, to_cursor
    return dict(frames=placed, overflow=offsets[cursor] if para < len(paragraphs) else None)


def store_source(story, frames):
    """Serialize one continuous source. Do not serialize host-generated text as code."""
    import hashlib
    import json
    from dataclasses import asdict
    from xml.sax.saxutils import escape

    source = json.dumps(dict(schema=1, story=story, frames=[asdict(f) for f in frames]),
                        ensure_ascii=True, allow_nan=False, sort_keys=True, separators=(",", ":"))
    if len(source) > 131072:
        raise ValueError("串排文字源过大")
    digest = hashlib.sha256(source.encode()).hexdigest()
    return ('<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
            '<rdf:Description rdf:about="" xmlns:pxFlow="https://15100px.menu/ns/text-flow/1.0/">'
            f'<pxFlow:source>{digest} {escape(source)}</pxFlow:source></rdf:Description></rdf:RDF></x:xmpmeta>')


def read_source(raw):
    import json
    import hashlib
    from backend.text_list import packet

    _, _, fields = packet(raw, namespace="https://15100px.menu/ns/text-flow/1.0/", field="source", limit=262144)
    if len(fields) != 1:
        raise ValueError("缺少唯一的串排源")
    _, node = fields[0]
    content = node.nodeValue or "".join(n.data for n in node.childNodes if n.nodeType == n.TEXT_NODE)
    digest, source = content.split(" ", 1)
    if hashlib.sha256(source.encode()).hexdigest() != digest:
        raise ValueError("串排文字源损坏")
    body = json.loads(source)
    if body.get("schema") != 1 or not 1 <= len(body["frames"]) <= 64:
        raise ValueError("无法读取串排文字源")
    return body["story"], [Frame(**f) for f in body["frames"]]
