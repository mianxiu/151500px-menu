"""Experimental linked-frame typesetting. Measurements are supplied by Photoshop.

Coordinates and type sizes are pixels at 72 ppi. Ranges index the original UTF-16
string, including CR paragraph breaks and tabs. Never insert display line breaks.
"""
from dataclasses import dataclass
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
    remains atomic. This prototype accepts a fixed column width and line height.
    """
    text, step = story["text"], story["leading"]
    if not text or "\n" in text or len(text) > 4096 or type(step) is not int or step <= 0:
        raise ValueError("正文或行距无效")
    if not frames or any(f.width != frames[0].width or min(f.width, f.lines) <= 0 for f in frames):
        raise ValueError("需要等宽的文字框")
    width = frames[0].width
    offsets = [0]
    for char in text:
        offsets.append(offsets[-1] + 1 + (ord(char) > 0xffff))
    runs = _run_styles(story, {u: i for i, u in enumerate(offsets)})
    tabs = story.get("tabs", [])
    last = 0
    for stop, alignment in tabs:
        if not last < stop <= width or alignment not in ("left", "center", "right"):
            raise ValueError("制表位无效")
        last = stop

    def segments(start, end, x):
        output = []
        i = start
        while i < end:
            j = i + 1
            while j < end and runs[j] == runs[i]:
                j += 1
            advance = measure(text[i:j], runs[i])
            if not isfinite(advance) or advance < 0:
                raise ValueError("文字宽度无效")
            output.append(dict(start=offsets[i], end=offsets[j], value=text[i:j], x=x, style=runs[i]))
            x += advance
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
    for paragraph in text.split("\r"):
        end = start + len(paragraph)
        rows = []
        while True:
            row, length = line(start, end)
            if length <= width:
                rows.append(row)
                break
            if "\t" in paragraph:
                raise ValueError("制表字段超过文字框")
            # Restrict breaks to word boundaries and independent CJK characters.
            choices = [i for i in range(start + 1, end)
                       if (text[i-1].isspace() or 0x2e80 <= ord(text[i-1]) <= 0x9fff)
                       and category(text[i])[0] != "M" and text[i] not in "。，、！？；：」』）"]
            while choices:
                i = choices.pop()
                row, length = line(start, i)
                if length <= width:
                    rows.append(row)
                    start = i
                    break
            else:
                raise ValueError("存在无法断行的长词")
        start = min(end + 1, len(text))
        rows[-1]["end"] = offsets[start]
        paragraphs.append(rows)

    allowed, flat = {0}, []
    for i, rows in enumerate(paragraphs):
        options = story.get("paragraphs", {}).get(str(i), {})
        head, tail = options.get("first", 1), options.get("last", 1)
        if any(type(v) is not int or v < 1 for v in (head, tail)):
            raise ValueError("最小保留行数无效")
        if not options.get("together"):
            allowed.update(range(len(flat) + head, len(flat) + len(rows) - tail + 1))
        flat.extend(rows)
        if not options.get("with_next") or i == len(paragraphs) - 1:
            allowed.add(len(flat))

    placed, pos = [], 0
    for frame in frames:
        end = max(n for n in allowed if pos <= n <= pos + frame.lines)
        items = []
        for line_no, row in enumerate(flat[pos:end], 1):
            items.extend({**r, "x": frame.x + r["x"], "y": frame.y + step * line_no} for r in row["runs"])
        placed.append(dict(start=flat[pos]["start"] if pos < len(flat) else offsets[-1],
                           end=flat[end-1]["end"] if end else 0, runs=items))
        pos = end
    return dict(frames=placed, overflow=flat[pos]["start"] if pos < len(flat) else None)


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
