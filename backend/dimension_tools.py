"""2D / 3D-XYZ dimension annotation validation, XMP persistence, local rig presets, and UXP dispatch."""
import asyncio
import base64
import json
import logging
import math
from pathlib import Path
import re
import secrets
import time
from .operation_target import validate_target
from .settings import atomic_json

DIMENSION_XMP_NS = 'https://15100px.menu/ns/dimension/1.0/'
DIMENSION_MIN_UXP = (0, 3, 285)
_MAX_ITEMS = 512
_MAX_SEGMENTS = 32
_MAX_POLYGONS = 8
_MAX_POLY_POINTS = 32
_MAX_COORD = 200000.0
_MAX_SOURCE_BYTES = 512 * 1024
_MAX_RIG_PRESETS = 32
_MAX_DRAFTS = 64

_XMP_ATTR_RE = re.compile(r'm15100:dimensionSource="([^"]+)"')
_XMP_ELEM_RE = re.compile(r'<m15100:dimensionSource[^>]*>([^<]+)</m15100:dimensionSource>')


def _valid_source_version(source):
    return isinstance(source, dict) and (source.get('schema') in (1, 2) or source.get('version') == 1)


def encode_dimension_xmp(source):
    if not _valid_source_version(source):
        raise ValueError('标注源数据格式无效')
    raw = json.dumps(source, ensure_ascii=False, separators=(',', ':')).encode('utf-8')
    if len(raw) > _MAX_SOURCE_BYTES:
        raise ValueError('标注源数据超出存储上限')
    encoded = base64.b64encode(raw).decode('ascii')
    ver = source.get('schema', source.get('version', 1))
    uid = source.get('group_uid')
    uid_attr = ''
    if isinstance(uid, str) and re.fullmatch(r'[A-Za-z0-9_-]{4,48}', uid):
        uid_attr = f' m15100:dimensionUid="{uid}"'
    return (
        '<?xpacket begin="\ufeff" id="W5M0MpCehiHzreSzNTczkc9d"?>\n'
        '<x:xmpmeta xmlns:x="adobe:ns:meta/">\n'
        '  <rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">\n'
        f'    <rdf:Description rdf:about="" xmlns:m15100="{DIMENSION_XMP_NS}" '
        f'm15100:dimensionVersion="{ver}"{uid_attr} m15100:dimensionSource="{encoded}"/>\n'
        '  </rdf:RDF>\n'
        '</x:xmpmeta>\n'
        '<?xpacket end="w"?>'
    )


def decode_dimension_xmp(raw_xmp):
    if not isinstance(raw_xmp, str) or DIMENSION_XMP_NS not in raw_xmp:
        return None
    match = _XMP_ATTR_RE.search(raw_xmp) or _XMP_ELEM_RE.search(raw_xmp)
    if not match:
        return None
    payload = re.sub(r'\s+', '', match.group(1))
    if not payload or len(payload) > (_MAX_SOURCE_BYTES * 4) // 3 + 16:
        return None
    try:
        decoded = base64.b64decode(payload, validate=True).decode('utf-8')
        data = json.loads(decoded)
    except Exception:
        return None
    if not _valid_source_version(data):
        return None
    has_rig = isinstance(data.get('rig'), dict) or isinstance(data.get('rigs'), list)
    if not has_rig or not isinstance(data.get('items'), list):
        return None
    return data


def _finite_number(value, low, high, label):
    if type(value) not in (int, float) or not math.isfinite(value) or not (low <= float(value) <= high):
        raise ValueError(f'{label}数值超出范围')
    return round(float(value), 3)


def _point2(value, label):
    if not isinstance(value, list) or len(value) != 2:
        raise ValueError(f'{label}坐标无效')
    return [
        _finite_number(value[0], -_MAX_COORD, _MAX_COORD, label),
        _finite_number(value[1], -_MAX_COORD, _MAX_COORD, label),
    ]


def _rgb(value, label):
    if (not isinstance(value, list) or len(value) != 3 or
            any(type(c) is not int or not (0 <= c <= 255) for c in value)):
        raise ValueError(f'{label}颜色无效')
    return list(value)


def validate_dimension_payload(params):
    if not isinstance(params, dict):
        raise ValueError('尺寸标注参数无效')
    allowed = {
        'revision', 'group_name', 'group_uid', 'existing_group_id',
        'parent_group_name', 'lock_group', 'source', 'rendered',
    }
    if set(params) - allowed:
        raise ValueError('尺寸标注包含未知参数')
    group_name = params.get('group_name', '尺寸标注')
    if not isinstance(group_name, str):
        raise ValueError('标注图层组名称无效')
    group_name = group_name.strip()[:120] or '尺寸标注'

    parent_group_name = params.get('parent_group_name', '')
    if parent_group_name is None:
        parent_group_name = ''
    if not isinstance(parent_group_name, str):
        raise ValueError('父图层组名称无效')
    parent_group_name = parent_group_name.strip()[:64]

    lock_group = params.get('lock_group', True)
    if type(lock_group) is not bool:
        raise ValueError('锁组开关参数无效')

    group_uid = params.get('group_uid')
    if group_uid is not None:
        if not isinstance(group_uid, str) or not re.fullmatch(r'[A-Za-z0-9_-]{4,48}', group_uid):
            raise ValueError('标注图层组唯一标识无效')

    existing_group_id = params.get('existing_group_id')
    if existing_group_id is not None:
        if type(existing_group_id) is not int or existing_group_id <= 0:
            raise ValueError('现有标注图层组 ID 无效')

    source = params.get('source')
    if not _valid_source_version(source):
        raise ValueError('缺少有效的标注源数据')
    raw_items = params.get('rendered')
    if not isinstance(raw_items, list) or not (1 <= len(raw_items) <= _MAX_ITEMS):
        raise ValueError(f'请先添加 1 至 {_MAX_ITEMS} 条尺寸标注')
    if not isinstance(source.get('items'), list) or len(source['items']) != len(raw_items):
        raise ValueError('标注源与写入条数不一致，请重新读取')
    xmp = encode_dimension_xmp(source)

    rendered = []
    for index, item in enumerate(raw_items):
        if not isinstance(item, dict):
            raise ValueError(f'第 {index + 1} 条标注参数无效')
        item_id = item.get('id', index + 1)
        if type(item_id) is not int or item_id <= 0:
            raise ValueError(f'第 {index + 1} 条标注编号无效')
        name = str(item.get('name') or f'标注 {item_id}').strip()[:64] or f'标注 {item_id}'
        color = _rgb(item.get('color'), f'第 {index + 1} 条标注')
        stroke_width = _finite_number(item.get('stroke_width', 2.0), 0.5, 60.0, '线宽')
        font_pt = _finite_number(item.get('font_pt', 16.0), 4.0, 600.0, '字号')

        raw_segs = item.get('stroke_segments')
        if not isinstance(raw_segs, list) or not (1 <= len(raw_segs) <= _MAX_SEGMENTS):
            raise ValueError(f'第 {index + 1} 条标注线段无效')
        stroke_segments = []
        for seg in raw_segs:
            if not isinstance(seg, list) or len(seg) != 2:
                raise ValueError(f'第 {index + 1} 条标注线段端点无效')
            stroke_segments.append([_point2(seg[0], '线段起点'), _point2(seg[1], '线段终点')])

        raw_polys = item.get('fill_polygons', [])
        if not isinstance(raw_polys, list) or len(raw_polys) > _MAX_POLYGONS:
            raise ValueError(f'第 {index + 1} 条标注箭头图形无效')
        fill_polygons = []
        for poly in raw_polys:
            if not isinstance(poly, list) or not (3 <= len(poly) <= _MAX_POLY_POINTS):
                raise ValueError(f'第 {index + 1} 条标注箭头顶点数无效')
            fill_polygons.append([_point2(pt, '箭头顶点') for pt in poly])

        text = item.get('text')
        if not isinstance(text, str) or not text.strip() or len(text) > 128:
            raise ValueError(f'第 {index + 1} 条标注文字无效')
        text_pos = _point2(item.get('text_pos'), '标注文字位置')
        text_angle = _finite_number(item.get('text_angle', 0.0), -180.0, 180.0, '标注文字角度')
        raw_matrix = item.get('text_matrix')
        text_matrix = None
        if raw_matrix is not None:
            if not isinstance(raw_matrix, list) or len(raw_matrix) != 4:
                raise ValueError(f'第 {index + 1} 条标注文字变换矩阵无效')
            text_matrix = [_finite_number(v, -8.0, 8.0, '文字矩阵') for v in raw_matrix]
            det = text_matrix[0] * text_matrix[3] - text_matrix[1] * text_matrix[2]
            if abs(det) < 0.05:
                raise ValueError(f'第 {index + 1} 条标注文字变换矩阵退化')

        entry = {
            'id': item_id,
            'name': name,
            'color': color,
            'stroke_width': stroke_width,
            'font_pt': font_pt,
            'stroke_segments': stroke_segments,
            'fill_polygons': fill_polygons,
            'text': text.strip(),
            'text_pos': text_pos,
            'text_angle': text_angle,
        }
        font = item.get('font_ps')
        if font is not None:
            if (not isinstance(font, str) or not font.strip() or len(font.encode('utf-8')) > 200
                    or any(ord(ch) < 32 or ord(ch) == 127 for ch in font)):
                raise ValueError('标注字体名称无效')
            entry['font_ps'] = font
        if 'arrow_color' in item:
            entry['arrow_color'] = _rgb(item['arrow_color'], '标注箭头')
        if 'arrow_segments' in item:
            arrows = item['arrow_segments']
            if ('arrow_color' not in entry or not isinstance(arrows, list) or not arrows
                    or len(arrows) + len(raw_segs) > _MAX_SEGMENTS):
                raise ValueError('标注箭头线段无效')
            entry['arrow_segments'] = []
            for seg in arrows:
                if not isinstance(seg, list) or len(seg) != 2:
                    raise ValueError('标注箭头端点无效')
                entry['arrow_segments'].append([_point2(seg[0], '箭头起点'), _point2(seg[1], '箭头终点')])
        line_style = item.get('line_style', 'solid')
        if line_style not in ('solid', 'dashed', 'dashdot'):
            raise ValueError(f'第 {index + 1} 条标注线型无效')
        entry['line_style'] = line_style
        if 'text_bold' in item:
            entry['text_bold'] = bool(item['text_bold'])
        if 'text_color' in item and item['text_color'] is not None:
            entry['text_color'] = _rgb(item['text_color'], f'第 {index + 1} 条标注文字')
        if 'badge_polygon' in item and item['badge_polygon'] is not None:
            bpoly = item['badge_polygon']
            if not isinstance(bpoly, list) or not (3 <= len(bpoly) <= _MAX_POLY_POINTS):
                raise ValueError(f'第 {index + 1} 条标注文字底框顶点无效')
            entry['badge_polygon'] = [_point2(pt, '文字底框顶点') for pt in bpoly]
            entry['badge_fill'] = _rgb(item.get('badge_fill'), f'第 {index + 1} 条标注文字底色')
            if item.get('badge_stroke') is not None:
                entry['badge_stroke'] = _rgb(item['badge_stroke'], f'第 {index + 1} 条标注文字底框描边')
        if text_matrix is not None:
            entry['text_matrix'] = text_matrix
        rendered.append(entry)

    result = {
        'group_name': group_name,
        'parent_group_name': parent_group_name,
        'lock_group': lock_group,
        'rendered': rendered,
        'xmp': xmp,
    }
    if source.get('compact_labels') is True and len(rendered) > 128:
        try:
            from .dimension_outlines import label_outlines
            outlines = label_outlines(rendered)
            if outlines:
                result['outlines'] = outlines
        except (ImportError, OSError, ValueError):
            logging.info('Using live text for dimension labels', exc_info=True)
    if group_uid is not None:
        result['group_uid'] = group_uid
    if existing_group_id is not None:
        result['existing_group_id'] = existing_group_id
    return result


def validate_rig_preset_data(rig):
    if not isinstance(rig, dict):
        raise ValueError('基准体预设数据无效')
    projection = rig.get('projection', 'perspective')
    if projection not in ('perspective', 'cylinder', 'ortho'):
        raise ValueError('基准体投影类型无效')
    unit = rig.get('unit', 'mm')
    if unit not in ('mm', 'cm', 'm', 'px', 'in'):
        raise ValueError('基准体单位无效')
    decimals = rig.get('decimals', 1)
    if type(decimals) is not int or not (0 <= decimals <= 2):
        raise ValueError('基准体小数位数无效')
    uniform_scale = bool(rig.get('uniform_scale', True))
    origin = _point2(rig.get('origin'), '基准体原点')
    raw_ends = rig.get('axis_end')
    raw_corners = rig.get('corner')
    raw_lens = rig.get('ref_length')
    if (not isinstance(raw_ends, list) or len(raw_ends) != 3 or
            not isinstance(raw_corners, list) or len(raw_corners) != 3 or
            not isinstance(raw_lens, list) or len(raw_lens) != 3):
        raise ValueError('基准体坐标或参考长度数量无效')
    axis_end = [_point2(p, '基准轴端点') for p in raw_ends]
    corner = [_point2(p, '基准角点') for p in raw_corners]
    ref_length = [_finite_number(v, 0.001, 10000000.0, '参考长度') for v in raw_lens]
    return {
        'projection': projection,
        'unit': unit,
        'decimals': decimals,
        'uniform_scale': uniform_scale,
        'origin': origin,
        'axis_end': axis_end,
        'corner': corner,
        'ref_length': ref_length,
    }


def load_rig_presets(path):
    if not isinstance(path, Path) or not path.exists():
        return []
    try:
        raw = json.loads(path.read_text('utf-8'))
    except (OSError, ValueError):
        return []
    rows = raw.get('rigs') if isinstance(raw, dict) else None
    if not isinstance(rows, list):
        return []
    cleaned = []
    seen_ids = set()
    for row in rows[:_MAX_RIG_PRESETS]:
        if not isinstance(row, dict):
            continue
        pid = row.get('id')
        name = row.get('name')
        if (not isinstance(pid, str) or not re.fullmatch(r'[A-Za-z0-9_-]{4,48}', pid) or pid in seen_ids or
                not isinstance(name, str) or not name.strip()):
            continue
        try:
            rig = validate_rig_preset_data(row.get('rig'))
        except ValueError:
            continue
        seen_ids.add(pid)
        cleaned.append({'id': pid, 'name': name.strip()[:64], 'rig': rig})
    return cleaned


def save_rig_preset(path, name, rig):
    if not isinstance(path, Path):
        raise ValueError('本地预设目录不可用')
    if not isinstance(name, str) or not name.strip():
        raise ValueError('请输入基准预设名称')
    clean_name = name.strip()[:64]
    clean_rig = validate_rig_preset_data(rig)
    presets = load_rig_presets(path)
    updated = False
    for entry in presets:
        if entry['name'] == clean_name:
            entry['rig'] = clean_rig
            updated = True
            break
    if not updated:
        if len(presets) >= _MAX_RIG_PRESETS:
            raise ValueError(f'本地基准预设最多保存 {_MAX_RIG_PRESETS} 个，请先删除旧预设')
        presets.append({
            'id': secrets.token_hex(6),
            'name': clean_name,
            'rig': clean_rig,
        })
    atomic_json(path, {'schema': 1, 'rigs': presets})
    return presets


def delete_rig_preset(path, preset_id):
    if not isinstance(path, Path):
        raise ValueError('本地预设目录不可用')
    if not isinstance(preset_id, str) or not re.fullmatch(r'[A-Za-z0-9_-]{4,48}', preset_id):
        raise ValueError('无效的基准预设标识')
    presets = load_rig_presets(path)
    remaining = [entry for entry in presets if entry['id'] != preset_id]
    if len(remaining) == len(presets):
        raise ValueError('未找到要删除的基准预设')
    atomic_json(path, {'schema': 1, 'rigs': remaining})
    return remaining


def dimension_doc_key(document, target, document_name=''):
    dw = int(round(float(document[0]))) if isinstance(document, (list, tuple)) and len(document) >= 2 else 0
    dh = int(round(float(document[1]))) if isinstance(document, (list, tuple)) and len(document) >= 2 else 0
    dpi = int(round(float(document[2]))) if isinstance(document, (list, tuple)) and len(document) >= 3 else 72
    clean_name = str(document_name or '').strip()[:120]
    if clean_name:
        return f'{clean_name}|{dw}x{dh}@{dpi}'
    doc_id = target.get('document_id', 0) if isinstance(target, dict) else 0
    return f'doc{doc_id}|{dw}x{dh}@{dpi}'


def _valid_group_key(group_key):
    return isinstance(group_key, str) and bool(re.fullmatch(r'[A-Za-z0-9_:-]{1,64}', group_key))


def load_dimension_drafts(path):
    if not isinstance(path, Path) or not path.exists():
        return {}
    try:
        raw = json.loads(path.read_text('utf-8'))
    except (OSError, ValueError):
        return {}
    entries = raw.get('drafts') if isinstance(raw, dict) else None
    if not isinstance(entries, dict):
        return {}
    cleaned = {}
    for key, row in entries.items():
        if not isinstance(key, str) or not isinstance(row, dict):
            continue
        doc_key = row.get('doc_key')
        group_key = row.get('group_key')
        source = row.get('source')
        if (not isinstance(doc_key, str) or not doc_key or
                not _valid_group_key(group_key) or not _valid_source_version(source)):
            continue
        cleaned[key] = {
            'doc_key': doc_key[:180],
            'group_key': group_key,
            'source': source,
            'tool_mode': 0 if row.get('tool_mode') == 0 else 1,
            'show_rig': bool(row.get('show_rig', True)),
            'saved_at': str(row.get('saved_at', ''))[:16],
            'updated_at': float(row.get('updated_at', 0.0)) if isinstance(row.get('updated_at'), (int, float)) else 0.0,
        }
    return cleaned


def save_dimension_draft(path, doc_key, group_key, source, *, tool_mode=1, show_rig=True):
    if not isinstance(path, Path):
        raise ValueError('本地草稿目录不可用')
    if not isinstance(doc_key, str) or not doc_key:
        raise ValueError('无效的文档标识')
    if not _valid_group_key(group_key):
        raise ValueError('无效的标注组草稿标识')
    if not _valid_source_version(source):
        raise ValueError('标注草稿数据格式无效')
    if not isinstance(source.get('items'), list) or len(source['items']) > _MAX_ITEMS:
        raise ValueError(f'每组最多保存 {_MAX_ITEMS} 条尺寸标注')
    encoded_len = len(json.dumps(source, ensure_ascii=False, separators=(',', ':')).encode('utf-8'))
    if encoded_len > _MAX_SOURCE_BYTES:
        raise ValueError('标注草稿超出存储上限')
    drafts = load_dimension_drafts(path)
    full_key = f'{doc_key}::{group_key}'
    saved_at = time.strftime('%H:%M:%S')
    drafts[full_key] = {
        'doc_key': doc_key[:180],
        'group_key': group_key,
        'source': source,
        'tool_mode': 0 if tool_mode == 0 else 1,
        'show_rig': bool(show_rig),
        'saved_at': saved_at,
        'updated_at': time.time(),
    }
    if len(drafts) > _MAX_DRAFTS:
        ordered = sorted(drafts.items(), key=lambda kv: kv[1].get('updated_at', 0.0), reverse=True)
        drafts = dict(ordered[:_MAX_DRAFTS])
    atomic_json(path, {'schema': 1, 'drafts': drafts})
    return saved_at


def delete_dimension_draft(path, doc_key, group_key):
    if not isinstance(path, Path) or not doc_key or not _valid_group_key(group_key):
        return False
    drafts = load_dimension_drafts(path)
    full_key = f'{doc_key}::{group_key}'
    if full_key not in drafts:
        return False
    del drafts[full_key]
    atomic_json(path, {'schema': 1, 'drafts': drafts})
    return True


def list_document_drafts(path, doc_key):
    if not isinstance(path, Path) or not doc_key:
        return {}
    drafts = load_dimension_drafts(path)
    result = {}
    for row in drafts.values():
        if row.get('doc_key') != doc_key:
            continue
        result[row['group_key']] = {
            'source': row['source'],
            'tool_mode': row['tool_mode'],
            'show_rig': row['show_rig'],
            'saved_at': row['saved_at'],
        }
    return result


class DimensionTools:
    def __init__(self, app):
        self.app = app
        self.snapshot = None

    def _presets_path(self):
        runtime = getattr(self.app, 'runtime', None)
        return runtime / 'dimension-rigs.json' if isinstance(runtime, Path) else None

    def _drafts_path(self):
        runtime = getattr(self.app, 'runtime', None)
        return runtime / 'dimension-drafts.json' if isinstance(runtime, Path) else None

    def handle_draft(self, params):
        saved = self.snapshot
        if not saved or not isinstance(params, dict):
            raise ValueError('标注草稿会话无效')
        op = params.get('op')
        group_key = params.get('group_key')
        if not _valid_group_key(group_key):
            raise ValueError('无效的草稿组标识')
        doc_key = saved.get('doc_key', '')
        drafts_path = self._drafts_path()
        if op == 'save':
            if set(params) - {'op', 'group_key', 'source', 'tool_mode', 'show_rig'}:
                raise ValueError('标注草稿包含未知参数')
            saved_at = save_dimension_draft(
                drafts_path, doc_key, group_key, params.get('source'),
                tool_mode=params.get('tool_mode', 1), show_rig=params.get('show_rig', True),
            )
            return {'op': 'save', 'group_key': group_key, 'saved_at': saved_at}
        if op == 'clear':
            if set(params) - {'op', 'group_key'}:
                raise ValueError('标注草稿清除参数无效')
            delete_dimension_draft(drafts_path, doc_key, group_key)
            return {'op': 'clear', 'group_key': group_key, 'saved_at': ''}
        raise ValueError('未知的标注草稿操作')

    def list_presets(self):
        return load_rig_presets(self._presets_path())

    def save_preset(self, params):
        if not isinstance(params, dict) or set(params) != {'name', 'rig'}:
            raise ValueError('基准预设保存参数无效')
        presets = save_rig_preset(self._presets_path(), params['name'], params['rig'])
        return {'saved_rigs': presets, 'message': f"已保存本地基准预设「{str(params['name']).strip()[:64]}」"}

    def delete_preset(self, params):
        if not isinstance(params, dict) or set(params) != {'id'}:
            raise ValueError('基准预设删除参数无效')
        presets = delete_rig_preset(self._presets_path(), params['id'])
        return {'saved_rigs': presets, 'message': '已删除本地基准预设'}

    async def read(self, params=None):
        if params is not None and (not isinstance(params, dict) or params):
            raise ValueError('无效的尺寸标注读取参数')
        started = time.monotonic()
        response = await asyncio.to_thread(
            self.app.bridge.transport.call, 'inspect', dimension_inspect=True, timeout=20
        )
        dim = response.get('dimension') if isinstance(response, dict) else None
        if not isinstance(dim, dict):
            raise RuntimeError('尺寸标注信息读取失败，请确认 UXP 插件已加载')
        metrics = dim.get('read_metrics')
        if isinstance(metrics, dict):
            timings = {k: metrics[k] for k in ('tree_ms', 'groups_ms', 'xmp_layers', 'xmp_batches',
                                              'size_groups', 'auto_size_group_id')
                       if type(metrics.get(k)) is int and 0 <= metrics[k] <= 1000000}
            logging.info('Dimension inspect elapsed_ms=%d route=%s metrics=%s',
                         (time.monotonic() - started) * 1000,
                         'multiGet' if metrics.get('route') == 'multiGet' else 'dom', timings)
        raw_target = dim.get('target')
        if not isinstance(raw_target, dict) or not raw_target.get('session'):
            raise RuntimeError('当前 Photoshop 文档目标无效')
        if raw_target.get('layer_ids') == [] and raw_target.get('active_layer_id') is None:
            doc_id = raw_target.get('document_id')
            if type(doc_id) is not int or doc_id <= 0:
                raise RuntimeError('当前 Photoshop 文档目标无效')
            target = {'document_id': doc_id, 'active_layer_id': None, 'layer_ids': []}
        else:
            target = validate_target(raw_target)
        target = {**target, 'session': raw_target['session']}
        doc = dim.get('document')
        if (not isinstance(doc, list) or len(doc) != 3 or
                any(type(v) not in (int, float) or not math.isfinite(v) or v <= 0 for v in doc)):
            raise RuntimeError('当前文档尺寸或分辨率无效')
        revision = dim.get('revision')
        if not isinstance(revision, str) or not revision:
            raise RuntimeError('尺寸标注版本标识无效')
        history = dim.get('canvas_history')
        if history is not None and type(history) is not int:
            history = None
        existing_group_id = dim.get('existing_group_id')
        if type(existing_group_id) is not int or existing_group_id <= 0:
            existing_group_id = 0
        existing_group_name = dim.get('existing_group_name')
        if not isinstance(existing_group_name, str):
            existing_group_name = ''
        raw_names = dim.get('existing_group_names')
        existing_group_names = []
        if isinstance(raw_names, list):
            for nm in raw_names[:256]:
                if isinstance(nm, str) and nm.strip():
                    existing_group_names.append(nm.strip()[:120])
        source = decode_dimension_xmp(dim.get('xmp'))
        if source is None:
            existing_group_id = 0
            existing_group_name = ''

        existing_groups = []
        existing_group_ids = set()
        raw_groups = dim.get('existing_groups')
        if isinstance(raw_groups, list):
            for g in raw_groups[:64]:
                if not isinstance(g, dict):
                    continue
                gid = g.get('id')
                gname = g.get('name')
                if type(gid) is not int or gid <= 0 or gid in existing_group_ids:
                    continue
                gsource = decode_dimension_xmp(g.get('xmp'))
                if gsource is None:
                    continue
                clean_gname = gname.strip()[:120] if isinstance(gname, str) and gname.strip() else '尺寸标注'
                existing_group_ids.add(gid)
                existing_groups.append({'id': gid, 'name': clean_gname, 'source': gsource})
        if existing_group_id > 0 and source is not None and existing_group_id not in existing_group_ids:
            existing_group_ids.add(existing_group_id)
            existing_groups.insert(0, {
                'id': existing_group_id,
                'name': existing_group_name or '尺寸标注',
                'source': source,
            })

        presets_path = self._presets_path()
        saved_rigs = load_rig_presets(presets_path) if presets_path else []
        doc_name = dim.get('document_name') if isinstance(dim.get('document_name'), str) else ''
        if not doc_name:
            desktop = getattr(self.app, 'desktop', None)
            lc = getattr(desktop, 'layer_context', None) if desktop else None
            if isinstance(lc, dict) and lc.get('document_id') == target.get('document_id'):
                doc_name = str(lc.get('document_name') or '')
        doc_key = dimension_doc_key(doc, target, doc_name)
        drafts_path = self._drafts_path()
        saved_drafts = list_document_drafts(drafts_path, doc_key) if drafts_path else {}

        self.snapshot = {
            'revision': revision,
            'target': target,
            'document': [float(doc[0]), float(doc[1]), float(doc[2])],
            'doc_key': doc_key,
            'canvas_history': history,
            'canvas_reference_available': dim.get('canvas_reference_available') is True,
            'existing_group_id': existing_group_id,
            'existing_group_ids': existing_group_ids,
            'dimension_only': True,
        }
        payload = {
            'revision': revision,
            'target': target,
            'document': self.snapshot['document'],
            'canvas_reference_available': self.snapshot['canvas_reference_available'],
            'existing_group_id': existing_group_id,
            'existing_group_names': existing_group_names,
            'existing_groups': existing_groups,
            'saved_rigs': saved_rigs,
            'saved_drafts': saved_drafts,
        }
        if presets_path is not None:
            payload['presets_path'] = str(presets_path)
        if existing_group_name:
            payload['existing_group_name'] = existing_group_name
        if source is not None:
            payload['source'] = source
        return payload

    async def apply(self, params, *, menu_guard=None):
        saved = self.snapshot
        if not saved or not isinstance(params, dict) or params.get('revision') != saved.get('revision'):
            raise ValueError('标注会话已过期，请重新读取画布')
        checked = validate_dimension_payload(params)
        if 'existing_group_id' in checked and checked['existing_group_id'] not in saved.get('existing_group_ids', set()):
            raise ValueError('现有标注图层组身份不匹配')
        checked['revision'] = saved['revision']
        result = await self.app.bridge.execute_dimension(
            saved['target'], checked, before_dispatch=menu_guard
        )
        # Clear temporary local draft once committed to Photoshop layer group XMP.
        drafts_path = self._drafts_path()
        doc_key = saved.get('doc_key', '')
        if drafts_path and doc_key:
            try:
                if 'existing_group_id' in checked:
                    if checked.get('group_uid'):
                        delete_dimension_draft(drafts_path, doc_key, checked['group_uid'])
                    delete_dimension_draft(drafts_path, doc_key, f"gid:{checked['existing_group_id']}")
                else:
                    delete_dimension_draft(drafts_path, doc_key, 'new')
            except OSError:
                pass
        suffix = []
        if checked.get('parent_group_name') and 'existing_group_id' not in checked:
            suffix.append(f"已放入 {checked['parent_group_name']} 组")
        receipt = result.get('result', result) if isinstance(result, dict) else result
        if isinstance(receipt, str):
            try:
                receipt = json.loads(receipt)
            except ValueError:
                receipt = None
        if isinstance(receipt, dict) and receipt.get('locked_parent_id'):
            suffix.append('已锁定 SIZE 父组')
        note = f"（{' · '.join(suffix)}）" if suffix else ''
        return {'message': f"已写入尺寸标注组「{checked['group_name']}」{note}", 'result': result}
