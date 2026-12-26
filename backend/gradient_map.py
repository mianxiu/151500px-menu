"""Production Gradient Map drafts and verification of persisted write receipts."""

import os
import re

from .operation_target import validate_target
from .shape_paint import paint


COMMAND = 'gradient.map'
MODAL_EXIT = {'schema': 1, 'engine': 'uxp-modal', 'exited': True}
MIN_EXECUTOR = (0, 3, 199)
ENDPOINTS = (0, 4096)
COLOR_READBACK_TOLERANCE = (1 / 257) + 1e-8


def trial_enabled():
    return os.environ.get('PX_MENU_GRADIENT_MAP_TRIAL') == '1'


def _positive(value):
    return type(value) is int and 0 < value < 2**53


def _revision(value):
    if not isinstance(value, str) or re.fullmatch(r'map-[a-f0-9]{32}', value) is None:
        raise ValueError('渐变映射已改变，请重新打开编辑')
    return value


def gradient(value):
    result = paint(value)
    if result['kind'] != 'gradient' or not result['enabled'] or result.get('method') != 'classic':
        raise ValueError('当前渐变映射的颜色格式未经验证')
    if result.get('options') != {'reverse': False, 'dither': False, 'smoothness': 4096}:
        raise ValueError('当前渐变映射包含不支持的设置')
    if result.get('opacity_stops') != [
        {'location': location, 'midpoint': 50, 'opacity': 100} for location in ENDPOINTS
    ]:
        raise ValueError('当前渐变映射包含不支持的不透明度设置')
    stops = result['stops']
    if len(stops) != len(ENDPOINTS) or any(
        set(stop) != {'rgb', 'location', 'midpoint', 'source'} or
        stop['location'] != location or stop['midpoint'] != 50 or stop['source'] != 'userStop'
        for stop, location in zip(stops, ENDPOINTS)
    ):
        raise ValueError('当前版本仅编辑符合条件的两个渐变映射端点')
    return result


def _target(value, session):
    result = validate_target(value)
    if (set(value) != {'session', 'document_id', 'active_layer_id', 'layer_ids'} or
            not isinstance(session, str) or not session or value['session'] != session or
            result['layer_ids'] != [result['active_layer_id']] or
            not all(_positive(result[key]) for key in ('document_id','active_layer_id'))):
        raise ValueError('请选择同一 Photoshop 会话中的单个渐变映射调整层')
    return {**result, 'session': session}


def menu_target(value):
    ids, active = value.get('layer_ids'), value.get('active_layer_id')
    if (value.get('gradient_map') is not True or value.get('kind') != 'adjustment' or
            value.get('locked') or value.get('background') or not isinstance(ids, list) or len(ids) != 1 or
            active is not None and (type(active) is not int or active != ids[0])):
        raise ValueError('当前菜单没有单选的未锁定渐变映射图层')
    session = value.get('session')
    return _target({'session': session, 'document_id': value.get('document_id'),
                    'active_layer_id': ids[0], 'layer_ids': list(ids)}, session)


def snapshot(value, target):
    if (not isinstance(value, dict) or value.get('available') is not True or
            value.get('target') != target or not _positive(value.get('history_id'))):
        raise ValueError('当前渐变映射调整层无法安全编辑')
    return {
        'revision': _revision(value.get('revision')), 'history_id': value['history_id'],
        'gradient': gradient(value.get('gradient')),
    }


def request_data(value, target, session):
    if (not isinstance(value, dict) or set(value) != {'revision', 'history_id', 'baseline', 'gradient'} or
            not _positive(value['history_id'])):
        raise ValueError('渐变映射写入状态已失效')
    baseline, requested = gradient(value['baseline']), gradient(value['gradient'])
    if requested == baseline:
        raise ValueError('渐变映射颜色没有变化')
    return {
        'target': _target(target, session), 'revision': _revision(value['revision']), 'history_id': value['history_id'],
        'baseline': baseline, 'gradient': requested,
    }


def _same_colors(actual, expected):
    return all(
        abs(a - b) <= COLOR_READBACK_TOLERANCE
        for left, right in zip(actual['stops'], expected['stops'])
        for a, b in zip(left['rgb'], right['rgb'])
    )


def terminal(response, expected):
    phase = response.get('phase')
    marker = response.get('execution_exit')
    exited = marker == MODAL_EXIT and type(marker['schema']) is int and marker['exited'] is True
    result = response.get('result')
    if phase == 'failed' and response.get('not_executed') is True:
        return (response.get('result_unknown') is False and result is None and
                (exited or response.get('error') == '请求在执行前已过期；未修改 Photoshop'))
    common = {
        'verified', 'target', 'revision', 'gradient', 'before_history', 'after_history', 'before_count', 'after_count',
    }
    mode_field = {'completed': 'previous_history', 'failed': 'rollback_verified'}.get(phase)
    if (not mode_field or not exited or response.get('result_unknown') is True or not isinstance(result, dict) or
            set(result) != common | {mode_field} or result.get('verified') is not True or
            result['target'] != expected['target'] or result['revision'] != expected['revision'] or
            not all(_positive(result[key]) for key in ('before_history', 'after_history', 'before_count', 'after_count')) or
            result['before_history'] != expected['history_id']):
        return False
    try:
        actual = gradient(result['gradient'])
    except ValueError:
        return False
    if phase == 'failed':
        return (response.get('result_unknown') is False and result['rollback_verified'] is True and
                actual == expected['baseline'] and result['after_history'] == result['before_history'] and
                result['after_count'] == result['before_count'])
    return (result['after_history'] != result['before_history'] and result['after_count'] == result['before_count'] + 1 and
            _positive(result['previous_history']) and result['previous_history'] == result['before_history'] and
            _same_colors(actual, expected['gradient']))
