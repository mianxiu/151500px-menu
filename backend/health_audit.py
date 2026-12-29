"""Automated 6-section 100-point backend health check & scorecard."""
import asyncio
import os
from pathlib import Path
import subprocess
import time

from .paths import hotkey_host_command, hotkey_host_present, resource_root
from .version import APP_VERSION


def _check_native_assets():
    root = resource_root()
    hotkey_dll = root / 'native/HotkeyHost.dll'
    hotkey_exe = root / 'native/HotkeyHost.exe'
    input_ctx = root / 'native/InputContext.dll'
    menu_dll = root / 'native/MenuHost.dll'
    menu_exe = root / 'native/MenuHost.exe'
    hotkey_ok = (hotkey_dll.is_file() and hotkey_dll.stat().st_size > 1024) or (hotkey_exe.is_file() and hotkey_exe.stat().st_size > 1024)
    menu_ok = (menu_dll.is_file() and menu_dll.stat().st_size > 1024) or (menu_exe.is_file() and menu_exe.stat().st_size > 1024)
    return {
        'hotkey_exe': hotkey_exe if hotkey_exe.is_file() else (hotkey_dll if hotkey_dll.is_file() else None),
        'hotkey_ok': hotkey_ok,
        'input_context_ok': input_ctx.is_file() and input_ctx.stat().st_size > 1024,
        'menu_exe_ok': menu_ok,
    }


def run_hotkey_selftest(exe_path=None, timeout=6.0):
    """Run HotkeyHost --self-test out-of-process (verifies KeyMachine, F2, D-1 claim ring)."""
    if exe_path:
        exe = Path(exe_path)
        if not exe.is_file():
            return {'ok': False, 'detail': '缺少 HotkeyHost 组件'}
        command = hotkey_host_command('--self-test') if exe.suffix.lower() == '.dll' else [str(exe), '--self-test']
    else:
        if not hotkey_host_present():
            return {'ok': False, 'detail': '缺少 HotkeyHost 组件'}
        command = hotkey_host_command('--self-test')
    flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0) if os.name == 'nt' else 0
    started = time.perf_counter()
    try:
        proc = subprocess.run(command, capture_output=True, text=True, timeout=timeout, creationflags=flags)
    except subprocess.TimeoutExpired:
        return {'ok': False, 'detail': f'自测超时（>{timeout:.0f}s）'}
    except OSError as exc:
        return {'ok': False, 'detail': f'无法启动自测：{exc}'}
    elapsed_ms = round((time.perf_counter() - started) * 1000)
    if proc.returncode == 0:
        return {'ok': True, 'detail': f'全部通过（{elapsed_ms} ms）', 'elapsed_ms': elapsed_ms}
    msg = (proc.stderr or proc.stdout or f'退出码 {proc.returncode}').strip().splitlines()[-1][:160]
    return {'ok': False, 'detail': msg, 'elapsed_ms': elapsed_ms}


def _section(sec_id, title, title_en, max_score, checks, *, fix_action='', fix_label='', fix_label_en='', fix_args=None):
    earned = 0
    applicable_max = 0
    has_fail = False
    has_warn = False
    all_pending = True
    for item in checks:
        pts = int(item.get('points', 0))
        sev = item.get('severity', 'ok')
        if sev != 'pending':
            all_pending = False
            applicable_max += pts
        if sev == 'ok':
            item['earned'] = pts
            earned += pts
        elif sev == 'warn':
            val = int(item.get('earned', pts // 2))
            item['earned'] = val
            earned += val
            has_warn = True
        elif sev == 'fail':
            item['earned'] = 0
            has_fail = True
        else:
            item['earned'] = 0

    if all_pending:
        status = 'pending'
    elif has_fail:
        status = 'red'
    elif has_warn:
        status = 'yellow'
    else:
        status = 'green'

    if status == 'green':
        summary = '全部通过'
        summary_en = 'All checks passed'
    elif status == 'pending':
        summary = '等待 Photoshop 联机后复检'
        summary_en = 'Pending Photoshop launch'
    else:
        bad = [c['name'] for c in checks if c.get('severity') in ('fail', 'warn')]
        summary = '待处理：' + '、'.join(bad[:2])
        summary_en = 'Needs attention: ' + ', '.join(bad[:2])

    return {
        'id': sec_id,
        'title': title,
        'title_en': title_en,
        'score': earned,
        'max_score': max_score,
        'applicable_max': applicable_max,
        'status': status,
        'summary': summary,
        'summary_en': summary_en,
        'fix_action': '' if status == 'green' else fix_action,
        'fix_label': '' if status == 'green' else fix_label,
        'fix_label_en': '' if status == 'green' else fix_label_en,
        'fix_args': fix_args or {},
        'checks': checks,
    }


def _menu_timing_detail(events):
    # Native presentation and layer delivery arrive on different workers.
    # Never pair by list order or by an epoch reused after a service restart.
    frame=next((e for e in reversed(events) if e.get('type')=='menu.e2e'
                and type(e.get('e2e_ms')) in (int,float) and 0<=e['e2e_ms']<60000),None)
    if not frame:return '无唤出阻塞记录'
    detail=f"最近首帧提交 {frame['e2e_ms']} ms"
    if not all(type(frame.get(k)) is int and frame[k]>0 for k in ('epoch','hook_tick_ms','time_ms')):
        return detail
    for row in reversed(events):
        if (row.get('type')=='menu.data_ready' and row.get('epoch')==frame['epoch'] and
                row.get('hook_tick_ms')==frame['hook_tick_ms'] and type(row.get('time_ms')) is int and
                abs(row['time_ms']-frame['time_ms'])<60000 and type(row.get('data_ready_ms')) is int and
                0<=row['data_ready_ms']<60000):
            return f"{detail}，图层数据就绪 {row['data_ready_ms']} ms"
    return detail


def evaluate_health_audit(status, *, hotkey_selftest=None, input_context_ok=True, menu_exe_ok=True, now_wall=None):
    """Evaluate 6-section 100-point health score from live backend status + offline probes."""
    now_wall = time.time() if now_wall is None else now_wall
    settings = status.get('settings') or {}
    ps = status.get('photoshop') or {}
    uxp = status.get('uxp') or {}
    flt = status.get('filter_install') or {}
    cnv = status.get('canvas_install') or {}
    menu = status.get('menu') or {}
    inp = status.get('input_diagnostics') or {}
    health = inp.get('health') or {}
    integrity = inp.get('integrity') or {}
    ime = status.get('input_language') or {}
    events = inp.get('hook_events') or inp.get('events') or []
    ps_connected = ps.get('connected') is True

    # 1. 后台与权限环境（20 分）
    svc_checks = []
    enabled = settings.get('enabled', True) is True
    svc_checks.append({
        'name': '扩展处于启用状态', 'points': 5,
        'severity': 'ok' if enabled else 'warn',
        'detail': f'v{status.get("version", APP_VERSION)} 在线运行中' if enabled else '当前已暂停扩展',
    })
    il_bad = integrity.get('mismatch') is True or inp.get('hook_blocked') is True
    svc_checks.append({
        'name': '进程权限级别一致（无 UIPI 阻止）', 'points': 6,
        'severity': 'fail' if il_bad else 'ok',
        'detail': integrity.get('message') or 'Windows 权限级别一致' if not il_bad else (integrity.get('message') or 'Hook 被权限策略阻止'),
    })
    pwr_off = health.get('power_throttling_disabled')
    svc_checks.append({
        'name': '进程电源节流保护已关闭 (H-14)', 'points': 5,
        'severity': 'ok' if pwr_off is True else ('warn' if pwr_off is None else 'fail'),
        'earned': 5 if pwr_off is True else (3 if pwr_off is None else 0),
        'detail': '已关闭节能调度与定时器合并' if pwr_off is True else ('等待首次健康上报' if pwr_off is None else '未关闭，空闲计时可能抖动'),
    })
    recovery_active = (ps.get('uxp_recovery') or {}).get('active') is True
    svc_checks.append({
        'name': '无未确认任务阻塞', 'points': 4,
        'severity': 'warn' if recovery_active else 'ok',
        'earned': 0 if recovery_active else 4,
        'detail': '存在待核对 UXP 写入，请在任务页处理' if recovery_active else '任务通道空闲',
    })
    svc_fix = ('service.restart.desktop', '桌面重启后台', 'Restart via Desktop', {}) if il_bad else (
        ('settings.patch', '恢复扩展', 'Resume', {'settings': {'enabled': True}}) if not enabled else ('', '', '', {})
    )
    sec_service = _section('service', '后台与权限环境', 'Service & Integrity', 20, svc_checks,
                           fix_action=svc_fix[0], fix_label=svc_fix[1], fix_label_en=svc_fix[2], fix_args=svc_fix[3])

    # 2. 扩展组件完整性（20 分）
    ext_checks = []
    uxp_ok = (uxp.get('installation') == 'installed' and uxp.get('enabled') is True
              and uxp.get('matches_builtin') is True and not uxp.get('error')
              and not (uxp.get('registration') or {}).get('needs_repair'))
    ext_checks.append({
        'name': 'UXP 执行插件完整且登记一致', 'points': 8,
        'severity': 'ok' if uxp_ok else 'fail',
        'detail': f"v{uxp.get('version', '?')} 已安装并登记" if uxp_ok else (uxp.get('error') or f"状态：{uxp.get('installation', 'unknown')}"),
    })
    flt_ok = flt.get('installation') == 'installed'
    ext_checks.append({
        'name': '诊断滤镜已安装校验一致', 'points': 6,
        'severity': 'ok' if flt_ok else ('warn' if flt.get('phase') == 'waiting' else 'fail'),
        'earned': 3 if (not flt_ok and flt.get('phase') == 'waiting') else 0,
        'detail': flt.get('message') or flt.get('installation', 'unknown'),
    })
    cnv_ok = cnv.get('installation') == 'installed'
    ext_checks.append({
        'name': '画布背景组件（Generator）校验一致', 'points': 6,
        'severity': 'ok' if cnv_ok else ('warn' if cnv.get('phase') == 'waiting' else 'fail'),
        'earned': 3 if (not cnv_ok and cnv.get('phase') == 'waiting') else 0,
        'detail': cnv.get('message') or cnv.get('installation', 'unknown'),
    })
    sec_ext = _section('extensions', '扩展组件完整性', 'Extensions & Plugins', 20, ext_checks,
                       fix_action='extensions.install_all', fix_label='一键安装 / 修复全部', fix_label_en='Install / Repair All')

    # 3. 按键 Hook 与双通道（20 分）
    hook_checks = []
    hook_running = inp.get('process_running') is True and (inp.get('configuration') or {}).get('acknowledged') is True
    dedicated = health.get('dedicated_hook_thread') is True and inp.get('state') not in ('stale', 'maintenance-failed')
    hook_checks.append({
        'name': '独立 TIME_CRITICAL 钩子线程在线', 'points': 6,
        'severity': 'ok' if (hook_running and dedicated) else ('warn' if hook_running else 'fail'),
        'earned': 4 if (hook_running and not dedicated) else 0,
        'detail': '已绑定并确认热键配置' if (hook_running and dedicated) else ('等待钩子健康上报' if hook_running else '热键进程未运行或未确认配置'),
    })
    if hotkey_selftest is None:
        hook_checks.append({'name': 'HotkeyHost 状态机 / F2 / 认领环自测', 'points': 6, 'severity': 'pending', 'detail': '点击「开始全面体检」执行离线自测'})
    else:
        hook_checks.append({
            'name': 'HotkeyHost 状态机 / F2 / 认领环自测', 'points': 6,
            'severity': 'ok' if hotkey_selftest.get('ok') else 'fail',
            'detail': hotkey_selftest.get('detail', ''),
        })
    other_gap = health.get('hook_gap_other_ms')
    if other_gap is None:
        other_gap = health.get('hook_thread_gap_ms', 0)
    slow_ext = (inp.get('slow_external_hook') or {}).get('active') is True
    recent_deaf = inp.get('last_deaf') is not None
    recent_missed = inp.get('last_missed_in_ps') is not None
    hook_clean = (int(other_gap or 0) <= 50) and not slow_ext and not recent_deaf and not recent_missed
    hook_detail = f"钩子间隔 {health.get('hook_thread_gap_ms', 0)} ms（非外部 {other_gap} ms）"
    if slow_ext:
        hook_detail = (inp.get('slow_external_hook') or {}).get('message') or '检测到外部慢钩子'
    elif recent_deaf:
        hook_detail = '近期发生过 Hook 失聪恢复'
    elif recent_missed:
        hook_detail = '近期观测到 PS 内未认领按键'
    hook_checks.append({
        'name': '钩子响应稳定（无失聪/漏键/慢钩子）', 'points': 8,
        'severity': 'ok' if hook_clean else ('warn' if not recent_deaf else 'fail'),
        'earned': 4 if (not hook_clean and not recent_deaf) else 0,
        'detail': hook_detail,
    })
    sec_hook = _section('hook', '按键 Hook 与双通道', 'Hotkey Hook & Dual Channel', 20, hook_checks,
                        fix_action='service.restart.desktop' if not hook_running else '',
                        fix_label='重启后台' if not hook_running else '',
                        fix_label_en='Restart backend' if not hook_running else '')

    # 4. 菜单渲染与响应（15 分）
    menu_checks = []
    menu_ready = menu.get('ready') is True or menu.get('waiting_for_photoshop') is True
    menu_checks.append({
        'name': '原生菜单组件与渲染管线就绪', 'points': 5,
        'severity': 'ok' if (menu_exe_ok and menu_ready) else ('warn' if menu_exe_ok else 'fail'),
        'earned': 3 if (menu_exe_ok and not menu_ready) else 0,
        'detail': '待命（Photoshop 未启动时自动释放内存）' if menu.get('waiting_for_photoshop') else ('MenuHost DirectX 11 就绪' if menu_ready else 'MenuHost 未就绪'),
    })
    stalls = [e for e in events if e.get('type') in ('menu.stall', 'menu.unresponsive')]
    menu_checks.append({
        'name': '无界面卡顿（>200 ms）或超时无响应', 'points': 5,
        'severity': 'ok' if not stalls else 'warn',
        'earned': 2 if stalls else 5,
        'detail': '近期 0 次卡顿 / 0 次超时' if not stalls else f'近期记录 {len(stalls)} 次卡顿/超时',
    })
    blocked = [e for e in events if e.get('type') == 'menu.show_blocked']
    menu_checks.append({
        'name': '唤出首帧响应通畅', 'points': 5,
        'severity': 'ok' if not blocked else 'warn',
        'earned': 3 if blocked else 5,
        'detail': _menu_timing_detail(events) if not blocked else f'近期 {len(blocked)} 次唤出被前台/状态阻止',
    })
    sec_menu = _section('menu', '菜单渲染与响应', 'Menu Render & Latency', 15, menu_checks)

    # 5. Photoshop 联机与版本（15 分）
    ps_checks = []
    if ps_connected:
        uxp_ready = ps.get('uxp_ready') is True
        ps_checks.append({
            'name': 'UXP 实时会话已握手', 'points': 5,
            'severity': 'ok' if uxp_ready else 'fail',
            'detail': f"PS {ps.get('photoshop_version', '?')} · UXP {ps.get('uxp_version', '?')}" if uxp_ready else (ps.get('message') or '等待 UXP 加载'),
        })
        ver_match = bool(ps.get('uxp_version') and ps.get('uxp_version') == uxp.get('version') == uxp.get('bundled_version'))
        ps_checks.append({
            'name': '已加载 UXP 与内置版本一致', 'points': 5,
            'severity': 'ok' if ver_match else 'warn',
            'earned': 2 if not ver_match else 5,
            'detail': f"均为 v{ps.get('uxp_version')}" if ver_match else f"加载 {ps.get('uxp_version')} / 内置 {uxp.get('bundled_version')}（需重启 PS）",
        })
        supported = (ps.get('capabilities') or {}).get('host_supported') is not False
        ps_checks.append({
            'name': 'Photoshop 宿主版本受支持', 'points': 5,
            'severity': 'ok' if supported else 'fail',
            'detail': f"Photoshop {ps.get('photoshop_version', '未知')}" if supported else '当前 PS 版本低于最低要求',
        })
    else:
        ps_checks.append({'name': 'UXP 实时会话握手', 'points': 5, 'severity': 'pending', 'detail': 'Photoshop 未启动，打开后自动复检'})
        ps_checks.append({'name': '已加载 UXP 版本一致', 'points': 5, 'severity': 'pending', 'detail': '等待 Photoshop 启动后核对'})
        ps_checks.append({'name': 'Photoshop 宿主版本受支持', 'points': 5, 'severity': 'pending', 'detail': '等待 Photoshop 启动后核对'})
    sec_ps = _section('photoshop', 'Photoshop 联机与版本', 'Photoshop Live Session', 15, ps_checks,
                      fix_action='photoshop.start' if not ps_connected else '',
                      fix_label='启动 Photoshop' if not ps_connected else '',
                      fix_label_en='Start Photoshop' if not ps_connected else '')

    # 6. 输入法防干扰保护（10 分）
    ime_checks = []
    ime_checks.append({
        'name': 'InputContext.dll 内置组件完整', 'points': 4,
        'severity': 'ok' if input_context_ok else 'fail',
        'detail': '内置原生组件校验正常' if input_context_ok else '缺少 InputContext.dll',
    })
    ime_enabled = settings.get('ime_hook', True) is True
    ime_failures = int(ime.get('policy_failures') or 0)
    ime_checks.append({
        'name': '输入法保护启用且无持续恢复异常', 'points': 3,
        'severity': 'ok' if (ime_enabled and ime_failures < 3) else 'warn',
        'earned': 1 if (not ime_enabled or ime_failures >= 3) else 3,
        'detail': '已启用，状态正常' if (ime_enabled and ime_failures < 3) else ('已关闭输入法防干扰' if not ime_enabled else f'近期恢复失败 {ime_failures} 次'),
    })
    if ps_connected:
        attached = inp.get('second_channel_attached') is True
        outside_bg = (ime.get('state') == 'outside' and ime.get('uia_available') is not False and not ime.get('error'))
        if attached:
            ime_checks.append({
                'name': 'PS 第二通道（DLL）已附着', 'points': 3,
                'severity': 'ok',
                'detail': '已附着（只读全键观测 + 输入法保护）',
            })
        elif outside_bg:
            ime_checks.append({
                'name': 'PS 第二通道（DLL）附着', 'points': 3,
                'severity': 'pending',
                'detail': 'Photoshop 当前在后台，切回 PS 前台后自动附着',
            })
        else:
            ime_checks.append({
                'name': 'PS 第二通道（DLL）已附着', 'points': 3,
                'severity': 'warn',
                'earned': 1,
                'detail': '未附着到当前 PS 窗口',
            })
    else:
        ime_checks.append({'name': 'PS 第二通道（DLL）附着', 'points': 3, 'severity': 'pending', 'detail': '等待 Photoshop 启动后附着'})
    sec_ime = _section('ime', '输入法防干扰保护', 'IME Protection', 10, ime_checks)

    sections = [sec_service, sec_ext, sec_hook, sec_menu, sec_ps, sec_ime]
    total_score = sum(s['score'] for s in sections)
    max_score = sum(s['max_score'] for s in sections)
    applicable_score = sum(s['score'] for s in sections if s['status'] != 'pending')
    applicable_max = sum(s['applicable_max'] for s in sections)
    has_red = any(s['status'] == 'red' for s in sections)
    has_yellow = any(s['status'] == 'yellow' for s in sections)
    all_green = (total_score == max_score) and not has_red and not has_yellow
    offline_all_green = (applicable_max > 0 and applicable_score == applicable_max) and not has_red and not has_yellow

    if all_green:
        grade = 'green'
        summary = f'全部通过（{total_score}/{max_score}），当前环境完全健康'
        summary_en = f'All checks passed ({total_score}/{max_score}). Everything is healthy.'
    elif offline_all_green:
        grade = 'green'
        if not ps_connected:
            summary = f'离线体检全部全绿（{applicable_score}/{applicable_max}），启动 Photoshop 后可完成联机项复检'
            summary_en = f'All offline checks passed ({applicable_score}/{applicable_max}). Start Photoshop to verify live connection.'
        else:
            summary = f'已测项目全部全绿（{applicable_score}/{applicable_max}），其余待条件满足后自动复检'
            summary_en = f'All applicable checks passed ({applicable_score}/{applicable_max}); remaining checks are pending.'
    elif not has_red and applicable_max > 0 and (applicable_score / applicable_max) >= 0.7:
        grade = 'yellow'
        summary = f'体检得分 {applicable_score}/{applicable_max}，存在待优化项，可按下方提示一键修复'
        summary_en = f'Score {applicable_score}/{applicable_max} with minor warnings. Use quick fixes below.'
    else:
        grade = 'red'
        summary = f'体检得分 {applicable_score}/{applicable_max}，存在需要修复的问题'
        summary_en = f'Score {applicable_score}/{applicable_max}. Action required to fix issues below.'

    return {
        'checked_at': round(now_wall, 3),
        'version': status.get('version', APP_VERSION),
        'score': total_score,
        'max_score': max_score,
        'applicable_score': applicable_score,
        'applicable_max': applicable_max,
        'all_green': all_green,
        'offline_all_green': offline_all_green,
        'ps_connected': ps_connected,
        'photoshop_connected': ps_connected,
        'hotkey_selftest_ran': hotkey_selftest is not None,
        'grade': grade,
        'summary': summary,
        'summary_en': summary_en,
        'sections': sections,
    }


async def run_health_audit(app, *, run_selftest=True):
    """Run full 6-section automated health check (safe, read-only + HotkeyHost --self-test)."""
    assets = await asyncio.to_thread(_check_native_assets)
    selftest_coro = asyncio.to_thread(run_hotkey_selftest, assets['hotkey_exe']) if run_selftest else None
    status_coro = app.dispatch('status', {})
    if selftest_coro is not None:
        status, selftest = await asyncio.gather(status_coro, selftest_coro)
    else:
        status, selftest = await status_coro, None
    return evaluate_health_audit(
        status,
        hotkey_selftest=selftest,
        input_context_ok=assets['input_context_ok'],
        menu_exe_ok=assets['menu_exe_ok'],
    )
