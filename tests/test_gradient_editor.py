import asyncio
import json
from copy import deepcopy
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest
from unittest.mock import AsyncMock, Mock, patch

from backend.gradient_acceptance import MAKE_GRADIENT
from backend.gradient_css import export_gradient, import_gradient
from backend.gradient_editor import GradientEditor, GradientWindow, OverlayStack, VIEW_SCRIPT, checked_draft, checked_view, draft_path, load_draft, map_window_ready
from backend.settings import DEFAULTS, DEFAULT_GRADIENT_TINT, validate
from backend.shared_gradient_map import SharedMapHost, SharedMapIpc, SharedMapTransportError
from backend.uxp_recovery import PendingUxp

BASE = {
    'revision':'initial:1',
    'fill':{'kind':'gradient','enabled':True,'method':'classic',
            'stops':[{'rgb':[11,22,33],'location':0,'origin':0,'midpoint':42,'source':'userStop'},
                     {'rgb':[60,70,80],'location':4096,'origin':1,'midpoint':50,'source':'userStop'}],
            'opacity_stops':[{'opacity':90,'location':0,'midpoint':53},{'opacity':20,'location':4096,'midpoint':50}],
            'options':{'style':'linear','angle':12,'scale':100,'reverse':False,'dither':False,'align':True,'smoothness':3072}},
    'stroke':{'kind':'solid','enabled':False,'rgb':[0,0,0],'width':1},
    'mask':{'feather':0,'density':100},
}

class GradientEditorTests(unittest.TestCase):
    def test_document_refresh_only_while_current_selection_waits_for_status(self):
        from backend.main import pending_menu_document
        from backend.wall_clock import wall_time_ms
        process = object()
        delivery = dict(epoch=7, accepted=True, request_id='first')
        selection = dict(menu_request_id='first', layer_ids=[8], plugin_time_ms=wall_time_ms(time.time))
        initial = dict(process=process, menu_document_host=None, visible=True, menu_epoch=7,
                       menu_context_delivery=delivery, menu_layer_context=selection)
        self.assertEqual(pending_menu_document(SimpleNamespace(**initial)), 7)
        self.assertIsNone(pending_menu_document(None))
        for change in (
            dict(visible=False), dict(process=None), dict(menu_document_host=process),
            dict(menu_epoch=8), dict(clipboard_epoch=7), dict(menu_layer_context=None),
            dict(menu_context_delivery=dict(delivery, accepted=False)),
            dict(menu_context_delivery=dict(delivery, request_id='second')),
            dict(menu_layer_context=dict(selection, layer_ids=[])),
            dict(menu_layer_context=dict(selection, plugin_time_ms=0)),
        ):
            with self.subTest(change=change):
                self.assertIsNone(pending_menu_document(SimpleNamespace(**{**initial, **change})))

    def test_overlay_budget_matches_utf8_preview_and_commit(self):
        from backend.mask_preview import MaskPreview
        row=dict(source=0,mode='normal',opacity=100,enabled=True)
        stack=OverlayStack([BASE['fill']],[row],names=['原始'])
        request=dict(id='a'*32,session='s'*32,token='t'*64)
        for count,stops in ((32,2),(5,26),(5,27)):
            with self.subTest(count=count,stops=stops), tempfile.TemporaryDirectory() as folder:
                draft=deepcopy(BASE)
                draft['fill']['stops']=[
                    dict(rgb=[11,22,33],location=round(i*4096/(stops-1)),midpoint=50,source='userStop')
                    for i in range(stops)]
                edits=[dict(row,name='高'*63+chr(0x4e00+i)) for i in range(count)]
                for entry in edits[:5]:
                    entry['gradient']=draft['fill']
                if stops==27:
                    with self.assertRaisesRegex(ValueError,'容量'):
                        stack.validate(edits,0,draft,BASE)
                    continue
                rows,value=stack.validate(edits,0,draft,BASE)
                preview=MaskPreview(1,value)
                preview.effect_stack=rows
                preview.bind(folder,request)
                for phase in ('preview','commit'):
                    if phase=='commit':
                        self.assertTrue(preview.update(value,commit=True,effect_stack=rows))
                        preview.publish()
                    packet=(Path(folder)/('mask-preview-'+request['id']+'.json')).read_bytes()
                    self.assertLessEqual(len(packet),16384)
                    parsed=json.loads(packet)
                    self.assertEqual(parsed['phase'],phase)
                    self.assertEqual(parsed['paint']['effect_stack'],edits)

    def test_vector_fill_angle_matches_host_without_changing_source(self):
        editor=GradientEditor(SimpleNamespace())
        editor.base=deepcopy(BASE)
        for angle,expected in [(73.82,74),(-42.5,-43),(-.48,0),(360,360)]:
            value=deepcopy(BASE)
            value['fill']['options']['angle']=angle
            for whole in (False,True):
                editor.whole_fill_angle=whole
                draft=editor.check_window_draft(value)
                self.assertEqual(draft['fill']['options']['angle'],expected if whole else angle)
                self.assertEqual(value['fill']['options']['angle'],angle)
                self.assertEqual(draft['stroke'],value['stroke'])
                self.assertEqual(editor.base,BASE)

    def test_overlay_names_follow_independent_copies_and_guard_source(self):
        row=dict(source=0,mode='normal',opacity=100,enabled=True)
        stack=OverlayStack([BASE['fill']],[row],names=['高光'])
        named=dict(row,name='阴影')
        rows,value=stack.validate([named,row],0,BASE,BASE)
        self.assertEqual(rows,[named,row])
        self.assertEqual(stack.validate([dict(row,name='高光')],0,BASE,BASE)[0],[row])
        for bad in ('', ' ', 'A\nB', '色'*65, False):
            with self.assertRaises(ValueError):
                stack.validate([dict(row,name=bad)],0,BASE,BASE)
        with self.assertRaises(ValueError):
            OverlayStack([BASE['fill']],[row]).validate([named],0,BASE,BASE)
        with tempfile.TemporaryDirectory() as folder:
            path=Path(folder)/'draft.json'
            path.write_text(json.dumps(dict(value,overlay_index=0,overlay_stack=rows,
                overlay_base=[row],overlay_names=['高光'])),encoding='utf8')
            stack.restore(path,BASE)
            self.assertEqual(stack.rows,rows)
            with self.assertRaisesRegex(ValueError,'名称'):
                OverlayStack([BASE['fill']],[row],names=['其他']).restore(path,BASE)

    def test_last_overlay_clear_rejects_stale_or_unconfirmed_requests(self):
        editor=GradientEditor(SimpleNamespace())
        editor.phase='editing'
        row=dict(source=0,mode='normal',opacity=100,enabled=True)
        editor.stack=OverlayStack([BASE['fill']],[row],can_clear=True)
        args=dict(clear_overlays=True,overlay_stack=[row],overlay_index=0,draft=BASE)
        for action,patch_args in [('gradient.update',{}),('gradient.apply',{'clear_overlays':1}),
                                   ('gradient.apply',{'overlay_stack':[]}),
                                   ('gradient.apply',{'overlay_stack':[dict(row,opacity=99)]})]:
            with self.assertRaisesRegex(ValueError,'确认当前列表'):
                asyncio.run(editor.request(action,{**args,**patch_args}))
        self.assertEqual(editor.stack.rows,[row])
        self.assertFalse(editor.cancel_requested)
        editor.stack=OverlayStack([BASE['fill']],[row],creating=True)
        with self.assertRaisesRegex(ValueError,'确认当前列表'):
            asyncio.run(editor.request('gradient.apply',args))

    def test_empty_overlay_is_scoped_to_compare_or_confirmed_commit(self):
        from backend.mask_preview import MaskPreview
        row=dict(source=0,mode='normal',opacity=100,enabled=True)
        for creating in (True,False):
            editor=GradientEditor(SimpleNamespace())
            editor.stack=OverlayStack([BASE['fill']],[row],creating=creating,can_clear=not creating)
            preview=MaskPreview(1,BASE)
            preview.effect_stack=[row]
            preview.creating_overlay=creating
            preview.can_clear_overlays=not creating
            with self.assertRaises(ValueError):
                preview.update(BASE,commit=creating,effect_stack=[])
            editor.update_preview(preview,BASE,original=creating,clear=not creating,commit=not creating)
            self.assertEqual(preview.effect_stack,[])
            self.assertEqual(editor.stack.rows,[row])
        with self.assertRaises(ValueError):
            OverlayStack([BASE['fill']],[row],creating=True,can_clear=True)

    def test_five_overlays_quantize_only_edited_effect_opacity(self):
        original=dict(source=0,mode='normal',enabled=True,opacity=100)
        inherited=dict(original,source=1,opacity=75.25)
        stack=OverlayStack([BASE['fill'],BASE['fill']],[original,inherited])
        for percent,expected in ((92.25,92),(92.5,93),(92.75,93),(0,0),(100,100)):
            first=dict(original,mode='linearBurn',opacity=percent)
            rows,_=stack.validate([first,original,inherited,original,original],0,BASE,BASE)
            self.assertEqual(rows,[dict(first,opacity=expected),original,inherited,original,original])
            self.assertEqual(first['opacity'],percent)
            self.assertEqual(stack.original,[original,inherited])
        with self.assertRaises(ValueError):
            stack.validate([dict(original,opacity=100.1)],0,BASE,BASE)

    def test_overlay_stack_uses_original_sources_and_restores_independent_copies(self):
        first=deepcopy(BASE['fill'])
        second=deepcopy(first)
        second['options']['angle']=135
        original=dict(source=0,mode='normal',opacity=84,enabled=True)
        sibling=dict(source=1,mode='multiply',opacity=57,enabled=True)
        stack=OverlayStack([first,second],[original,sibling])
        draft=deepcopy(BASE)
        draft['fill']['options']['angle']=75
        copy=dict(sibling,enabled=False,opacity=42,gradient=draft['fill'])
        rows,value=stack.validate([sibling,copy,original],1,draft,BASE)
        with tempfile.TemporaryDirectory() as root:
            path=Path(root)/'overlay.json'
            path.write_text(json.dumps(dict(value,overlay_index=1,overlay_base=stack.original,overlay_stack=rows)),encoding='utf8')
            self.assertEqual(stack.restore(path,BASE),(1,value,False))
            self.assertTrue(stack.changed)
            self.assertEqual(stack.select(0),(second,second))
            self.assertEqual(stack.select(1),(second,draft['fill']))
            self.assertEqual(stack.select(2),(first,first))
            with self.assertRaises(ValueError):
                OverlayStack([first,second],[original,dict(sibling,opacity=50)]).restore(path,BASE)
            legacy=dict(value,overlay_index=1,overlay_order=[1,0],overlay_edits=[dict(index=0,gradient=first)])
            path.write_text(json.dumps(legacy),encoding='utf8')
            self.assertEqual(stack.restore_legacy(path,BASE),(0,value,False))
            self.assertEqual(stack.select(0),(second,draft['fill']))
            self.assertEqual(stack.select(1),(first,first))
            self.assertEqual(json.loads(path.read_text('utf8')),legacy)
        for bad in ([],[dict(copy,source=True)],[dict(copy,source=2)],[dict(copy,opacity=-1)],
                    [dict(copy,mode='bad')],[original],[copy]*33):
            with self.assertRaises(ValueError):
                stack.validate(bad,0,draft,BASE)

    def test_preview_handoff_never_grants_focus_to_a_foreign_window_or_expired_target(self):
        gui=Mock()
        editor=GradientEditor(SimpleNamespace(desktop=SimpleNamespace(gui=gui)))
        editor.owner,editor.hwnd,editor.legacy_preview=12,24,True
        editor.in_scope=Mock(side_effect=[False,True])
        editor.require_focus=Mock()
        gui.GetForegroundWindow.side_effect=[0,12]
        with patch('backend.gradient_editor.time.sleep'):
            editor.require_preview_focus()
        editor.require_focus.assert_called_once_with()
        editor.in_scope=Mock(return_value=False)
        gui.GetForegroundWindow.side_effect=[0,99]
        with self.assertRaises(RuntimeError):editor.require_preview_focus()
        gui.GetForegroundWindow.side_effect=None
        gui.GetForegroundWindow.return_value=0
        with patch('backend.gradient_editor.time.monotonic',side_effect=[1.,1.09]):
            with self.assertRaises(RuntimeError):editor.require_preview_focus()
        editor.cancel_requested=True
        with self.assertRaises(RuntimeError):editor.require_preview_focus()
        editor.require_focus.assert_called_once_with()

    def test_focus_handoff_between_preview_checks_rechecks_the_original_owner(self):
        gui=Mock()
        editor=GradientEditor(SimpleNamespace(desktop=SimpleNamespace(gui=gui)))
        editor.owner,editor.hwnd,editor.legacy_preview=12,24,True
        editor.await_preview_scope=Mock(return_value=True)
        editor.require_focus=Mock(side_effect=[RuntimeError(),None,RuntimeError()])
        gui.GetForegroundWindow.side_effect=[0,99]
        editor.require_preview_focus()
        with self.assertRaises(RuntimeError):editor.require_preview_focus()
        self.assertEqual(editor.require_focus.call_count,3)
        self.assertEqual(editor.await_preview_scope.call_count,3)

    def test_tint_setting_migrates_and_only_accepts_rgb_or_off(self):
        old = {key:value for key,value in DEFAULTS.items() if key != 'gradient_layer_tint'}
        self.assertEqual(validate(old)['gradient_layer_tint'],DEFAULT_GRADIENT_TINT)
        self.assertEqual(validate({**old,'gradient_layer_tint':'#ABC456'})['gradient_layer_tint'],'#abc456')
        self.assertEqual(validate({**old,'gradient_layer_tint':''})['gradient_layer_tint'],'')
        with self.assertRaises(ValueError):
            validate({**old,'gradient_layer_tint':'red'})

    def test_gradient_hover_preference_defaults_to_overlay_and_preserves_explicit_choice(self):
        from backend.settings import Settings
        old = {key:value for key,value in DEFAULTS.items() if key != 'gradient_direct_overlay'}
        self.assertTrue(validate(old)['gradient_direct_overlay'])
        self.assertTrue(validate({**old, 'gradient_direct_overlay':False})['gradient_direct_overlay'])
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'settings.json'
            settings = Settings(path)
            settings.save({**old, 'gradient_direct_overlay':True})
            with self.assertRaises(ValueError):
                settings.save({**old, 'gradient_direct_overlay':'true'})
            self.assertTrue(Settings(path).get()['gradient_direct_overlay'])

    def test_overlay_refuses_unusable_photoshop_geometry(self):
        view={'matrix':[0, .5, -.5, 0, -75, 60],'viewport':[-960,30,0,900],
              'document':[600,400],'layer':[100,100,400,350]}
        self.assertEqual(checked_view(view),view)
        for invalid in ({'matrix':[1,2,1,2,0,0]},{'viewport':[0,0,-20,50]},
                        {'layer':[1,2,3,float('inf')]},{'document':[True,10]}):
            with self.assertRaises(ValueError):checked_view({**view,**invalid})

    def test_old_draft_inherits_only_new_center_fields(self):
        base=deepcopy(BASE)
        base['fill']['options'].update(offset_x=25.5,offset_y=-37.25)
        with tempfile.TemporaryDirectory() as root:
            path=Path(root)/'draft.json'
            old=deepcopy(BASE)
            old['fill']['options']['scale']=125
            path.write_text(json.dumps(old),'utf-8')
            actual=load_draft(path,base)
            self.assertEqual(actual['fill']['options'],{**base['fill']['options'],'scale':125})
            for value in (1001,-1001,True,'0',None,float('nan')):
                invalid=deepcopy(actual)
                invalid['fill']['options']['offset_x']=value
                with self.assertRaises(ValueError):checked_draft(base,invalid)
            old['fill']['options'].pop('angle')
            path.write_text(json.dumps(old),'utf-8')
            with self.assertRaises(ValueError):load_draft(path,base)

    def test_resume_matches_saved_target_and_original_style(self):
        target={'session':'first','document_id':5,'active_layer_id':4}
        snapshot={'baseline':'unchanged','document_path':r'C:\Art','document_name':'same.psd'}
        with tempfile.TemporaryDirectory() as root:
            path=draft_path(root,target,snapshot)
            self.assertEqual(path,draft_path(root,{**target,'session':'second','document_id':80},snapshot))
            self.assertNotEqual(path,draft_path(root,target,{**snapshot,'baseline':'modified'}))
            self.assertNotEqual(path,draft_path(root,target,{**snapshot,'document_name':'other.psd'}))
            value=deepcopy(BASE)
            value['fill']['opacity_stops'][0]['opacity']=24.5
            path.parent.mkdir()
            path.write_text(json.dumps(value),'utf-8')
            self.assertEqual(load_draft(path,{**BASE,'revision':'fresh:2'}),{**value,'revision':'fresh:2'})
            path.write_text('{bad json','utf-8')
            with self.assertRaises(ValueError):load_draft(path,BASE)
            self.assertEqual(path.read_text('utf-8'),'{bad json')

    def test_gradient_draft_rejects_unrelated_changes_and_invalid_values(self):
        for change in (
            lambda v:v['stroke'].update(width=9),
            lambda v:v['mask'].update(density=30),
            lambda v:v['fill']['opacity_stops'][0].update(opacity=101),
            lambda v:v['fill']['options'].update(smoothness=4097),
            lambda v:v['fill']['stops'][0].update(origin=32),
            lambda v:v['fill']['stops'][0].update(midpoint=50.25),
            lambda v:v['fill'].pop('opacity_stops'),
        ):
            value=deepcopy(BASE)
            change(value)
            with self.assertRaises(ValueError):checked_draft(BASE,value)
        self.assertEqual(checked_draft(BASE,BASE),BASE)

    def test_midpoint_limits_are_independent_of_position_and_opacity(self):
        for lane in ('stops', 'opacity_stops'):
            for mid in (0, 1, 4, 5, 6, 94, 95, 96, 99, 100):
                with self.subTest(lane=lane, midpoint=mid):
                    draft = deepcopy(BASE)
                    nodes = draft['fill'][lane]
                    nodes[1]['midpoint'] = mid
                    before = deepcopy(draft)
                    checked = checked_draft(BASE, draft)
                    before['fill'][lane][1]['midpoint'] = max(5, min(95, mid))
                    self.assertEqual(checked, before)
                    self.assertEqual(nodes[1]['midpoint'], mid)
                    self.assertEqual(checked_draft(checked, checked), checked)
            for field, value in [('location', -1), ('midpoint', -1), ('midpoint', 101)]:
                draft = deepcopy(BASE)
                draft['fill'][lane][0][field] = value
                with self.assertRaises(ValueError):
                    checked_draft(BASE, draft)

    def test_css_midpoint_uses_right_stop_for_both_tracks(self):
        gradient=import_gradient('linear-gradient(90deg in srgb, black, white)',320,160)
        for key in ('stops','opacity_stops'):
            gradient[key][0]['midpoint']=10
            gradient[key][1]['midpoint']=25
        gradient['opacity_stops'][0]['opacity']=0
        css=export_gradient(gradient,320,160)
        self.assertIn('rgb(127.5 127.5 127.5 / 50%) 25%',css)
        self.assertNotIn(' 10%',css)

    def test_css_gradient_round_trips_radial_units_direction_alpha_and_hard_stops(self):
        for css in (
            'linear-gradient(to right, red 0 25%, rgb(0 0 255 / 25%) 25% 100%)',
            'linear-gradient(140deg in oklab, #f00 0%, rgb(0 0 255 / 25%) 100%)',
            'radial-gradient(circle 40px at 25% 75% in srgb, green 0%, transparent 100%)',
            'linear-gradient(90deg, rebeccapurple -50%, white 150%)',
        ):
            with self.subTest(css=css):
                original=import_gradient(css,320,160)
                self.assertEqual(import_gradient(export_gradient(original,320,160),320,160),original)

    def test_css_gradient_rejects_unrepresentable_or_malformed_values(self):
        for css in (
            'linear-gradient(red, url(example.png))',
            'linear-gradient(45deg in display-p3, red, blue)',
            'radial-gradient(ellipse farthest-side, red, blue)',
            'linear-gradient(red 2px, blue 70%)',
        ):
            with self.subTest(css=css), self.assertRaises(ValueError):
                import_gradient(css,0,0)

    def test_css_clipboard_uses_existing_draft_validation_and_layer_bounds(self):
        base=deepcopy(BASE)
        base['fill']['options'].update(offset_x=0,offset_y=0)
        editor=GradientEditor(SimpleNamespace())
        editor.require_focus=Mock()
        editor.phase,editor.base,editor.vector='editing',base,True
        editor.view={'document':[600,400],'layer':[100,100,420,260]}
        event={'channel':'fill','draft':deepcopy(base),
               'text':'radial-gradient(circle 40px at 25% 75%, red, blue)'}
        response=editor.css_clipboard(event,'gradient.css.paste')
        self.assertEqual(response['paint']['options']['scale'],25)
        self.assertEqual(response['paint']['options']['offset_x'],-25)
        self.assertEqual(response['paint']['options']['offset_y'],25)
        self.assertEqual(response['paint']['options']['smoothness'],3072)
        self.assertEqual(editor.base,base)
        copy={'channel':'fill','draft':{**base,'fill':response['paint']}}
        self.assertIn('circle 40px at 25% 75%',editor.css_clipboard(copy,'gradient.css.copy')['text'])
        event['draft']['stroke']['width']=2
        with self.assertRaises(ValueError):
            editor.css_clipboard(event,'gradient.css.paste')

    def test_fixed_fixture_and_legacy_preview_parse(self):
        legacy=(Path(__file__).resolve().parents[1]/'jsx/legacy_shape_preview.jsx').read_text('utf-8')
        check=subprocess.run(['node','-e',"for(const s of JSON.parse(require('node:fs').readFileSync(0,'utf8')))new (require('node:vm').Script)(s);"],
                             input=json.dumps(['(function(){'+MAKE_GRADIENT+'})()',legacy,VIEW_SCRIPT]),capture_output=True,text=True,timeout=10,creationflags=0x08000000)
        self.assertEqual(check.returncode,0,check.stderr)


class GradientInputRegistrationTests(unittest.TestCase):
    def test_registration_requires_hook_ack_before_editor_opens(self):
        import threading
        from backend.desktop import Desktop
        desktop=SimpleNamespace(native_applied=threading.Condition(),native_applied_sequence=4,_native_config=Mock(return_value=4))
        Desktop.register_gradient_window(desktop,101,202)
        self.assertEqual(desktop.gradient_window,(101,202))
        desktop._native_config.return_value=0
        with self.assertRaisesRegex(RuntimeError,'输入保护未就绪'):
            Desktop.register_gradient_window(desktop,303,202)


class GradientMapHandoffTests(unittest.IsolatedAsyncioTestCase):
    def test_ready_marker_binds_owner_and_exact_map_generation(self):
        marker = 'PhotoshopMenu.GradientMap.ReadyGeneration.v1'
        owner_prop = 'PhotoshopMenu.GradientNavigation.Owner.v1'
        props = {owner_prop: 75}
        get_prop = Mock(side_effect=lambda hwnd, key: props.get(key) if hwnd == 99 else None)
        with patch('ctypes.windll', SimpleNamespace(user32=SimpleNamespace(GetPropW=get_prop)), create=True):
            self.assertFalse(map_window_ready(99, 75, 71))
            props[marker] = 70
            self.assertFalse(map_window_ready(99, 75, 71))
            props[marker] = 71
            self.assertFalse(map_window_ready(99, 76, 71))
            self.assertFalse(map_window_ready(100, 75, 71))
            self.assertTrue(map_window_ready(99, 75, 71))

    def opening(self, *, map_edit):
        desktop = SimpleNamespace(visible=True, menu_epoch=6, target=75, gradient_window=(99, 75),
                                  gui=SimpleNamespace(IsWindow=Mock(return_value=True),
                                                      IsWindowVisible=Mock(return_value=True)),
                                  sync_native=Mock())
        process = SimpleNamespace(returncode=None, stdin=Mock())
        editor = GradientEditor(SimpleNamespace(desktop=desktop))
        editor.owner, editor.hwnd, editor.target = 75, 99, {'layer_ids': [9]}
        editor.draft, editor.base = deepcopy(BASE), deepcopy(BASE)
        editor.phase, editor.title, editor.channel = 'editing', 'gradient fixture', 'fill'
        editor.theme, editor.font, editor.vector = 'dark-gray', 'small', False
        editor.map_context = {'revision': 'map-test'} if map_edit else None
        editor.map_generation = 71 if map_edit else None
        editor.send, editor.read_window = AsyncMock(), AsyncMock()
        warmup = asyncio.get_running_loop().create_future()
        warmup.set_result((process, 99))
        return editor, desktop, process, warmup

    async def test_visible_loading_window_does_not_complete_map_handoff(self):
        editor, desktop, _, warmup = self.opening(map_edit=True)
        marker_checked = asyncio.Event()
        acknowledged = False

        def ready(hwnd, owner, generation):
            self.assertEqual((hwnd, owner, generation), (99, 75, 71))
            marker_checked.set()
            return acknowledged

        with patch('backend.gradient_editor.map_window_ready', side_effect=ready):
            opening = asyncio.create_task(editor.start_window(desktop, 6, warmup))
            await asyncio.wait_for(marker_checked.wait(), 1)
            self.assertFalse(opening.done())
            self.assertIsNone(editor.window)
            self.assertIsNone(editor.reader)
            acknowledged = True
            await asyncio.wait_for(opening, 1)
            await editor.reader
        self.assertEqual(editor.window.hwnd, 99)
        self.assertEqual(editor.send.await_args.args[0]['map_generation'], 71)

    async def test_map_handoff_rejects_changed_menu_before_ready(self):
        editor, desktop, process, warmup = self.opening(map_edit=True)

        def change_epoch(*_):
            desktop.menu_epoch = 7
            return False

        with patch('backend.gradient_editor.map_window_ready', side_effect=change_epoch):
            with self.assertRaisesRegex(RuntimeError, '菜单或 Photoshop 工作区已改变'):
                await editor.start_window(desktop, 6, warmup)
        self.assertIsNone(editor.window)
        process.stdin.close.assert_called_once()
        self.assertEqual(desktop.gradient_window, (0, 0))

    async def test_ordinary_editor_keeps_existing_visible_window_handoff(self):
        editor, desktop, _, warmup = self.opening(map_edit=False)
        with patch('backend.gradient_editor.map_window_ready') as ready:
            await editor.start_window(desktop, 6, warmup)
            await editor.reader
        ready.assert_not_called()
        self.assertEqual(editor.window.hwnd, 99)


class GradientLoadingFocusTests(unittest.IsolatedAsyncioTestCase):
    def opening(self):
        target = {'session': 'host', 'document_id': 7, 'layer_ids': [9], 'active_layer_id': 9}
        gui = SimpleNamespace(GetForegroundWindow=Mock(return_value=87), GetWindow=Mock(return_value=75),
                              IsWindow=Mock(return_value=True), IsWindowVisible=Mock(return_value=True),
                              SendMessageTimeout=Mock())
        desktop = SimpleNamespace(visible=True, hwnd=87, menu_epoch=6, target=75, menu_layer_context=target,
                                  require_action_focus=Mock(), register_gradient_window=Mock(),
                                  _workspace_root=lambda hwnd: 75 if hwnd == 751 else None,
                                  _is_menu_window=lambda hwnd: hwnd == 87, input_focus=None, input_language=None, gui=gui)
        transport = SimpleNamespace(call=Mock(return_value={'target': target}))
        editor = GradientEditor(SimpleNamespace(desktop=desktop, bridge=SimpleNamespace(transport=transport)))
        editor.owner, editor.theme, editor.font = 75, 'dark-gray', 'small'
        editor.send = AsyncMock()
        process = SimpleNamespace(stdin=Mock())
        warmup = asyncio.get_running_loop().create_future()
        warmup.set_result((process, 98))
        return editor, desktop, transport, process, warmup

    @staticmethod
    def message_error(code=1460):
        from pywintypes import error
        return error(code, 'SendMessageTimeout', 'test Win32 result')

    async def test_late_same_workspace_focus_after_timeout_is_verified_without_replay(self):
        editor, desktop, transport, process, warmup = self.opening()
        desktop.gui.SendMessageTimeout.side_effect = self.message_error()

        async def late_focus(_seconds):
            desktop.gui.GetForegroundWindow.return_value = 751

        with patch('backend.gradient_editor.asyncio.sleep', side_effect=late_focus) as poll:
            await editor.show_loading(desktop, 6, warmup)
        poll.assert_awaited_once_with(.01)
        desktop.gui.SendMessageTimeout.assert_called_once_with(87, 0x8019, 75, 0, 2, 500)
        transport.call.assert_called_once()
        call = transport.call.call_args
        self.assertEqual(call.args, ('capture',))
        self.assertEqual(call.kwargs['expected_session'], 'host')
        self.assertEqual(call.kwargs['timeout'], 6)
        call.kwargs['before_publish']()
        editor.send.assert_awaited_once_with({'type': 'gradient.loading', 'epoch': 6, 'theme': 'dark-gray', 'font': 'small'})
        process.stdin.close.assert_not_called()

    async def test_timeout_with_no_focus_stops_at_existing_poll_bound(self):
        editor, desktop, transport, process, warmup = self.opening()
        desktop.gui.SendMessageTimeout.side_effect = self.message_error()
        with patch('backend.gradient_editor.asyncio.sleep', new_callable=AsyncMock) as poll:
            with self.assertRaisesRegex(RuntimeError, '工作区未取得焦点'):
                await editor.show_loading(desktop, 6, warmup)
        self.assertEqual(poll.await_count, 50)
        desktop.gui.SendMessageTimeout.assert_called_once()
        transport.call.assert_not_called()
        editor.send.assert_not_awaited()
        process.stdin.close.assert_called_once()

    async def test_foreign_or_changed_menu_after_timeout_does_not_continue(self):
        changes = {
            'foreign': lambda desktop: setattr(desktop.gui.GetForegroundWindow, 'return_value', 332),
            'epoch': lambda desktop: setattr(desktop, 'menu_epoch', 7),
            'hwnd': lambda desktop: setattr(desktop, 'hwnd', 88),
            'owner': lambda desktop: setattr(desktop.gui.GetWindow, 'return_value', 76),
            'visibility': lambda desktop: setattr(desktop.gui.IsWindowVisible, 'return_value', False),
        }
        for label, change in changes.items():
            with self.subTest(change=label):
                editor, desktop, transport, process, warmup = self.opening()

                def timed_out(*_):
                    change(desktop)
                    raise self.message_error()

                desktop.gui.SendMessageTimeout.side_effect = timed_out
                with self.assertRaisesRegex(RuntimeError, '工作区未取得焦点|工作区已改变'):
                    await editor.show_loading(desktop, 6, warmup)
                desktop.gui.SendMessageTimeout.assert_called_once()
                transport.call.assert_not_called()
                editor.send.assert_not_awaited()
                process.stdin.close.assert_called_once()

    async def test_late_focus_does_not_accept_a_different_selection(self):
        editor, desktop, transport, process, warmup = self.opening()

        def timed_out(*_):
            desktop.gui.GetForegroundWindow.return_value = 751
            raise self.message_error()

        desktop.gui.SendMessageTimeout.side_effect = timed_out
        transport.call.return_value = {'target': {**desktop.menu_layer_context, 'layer_ids': [10], 'active_layer_id': 10}}
        with self.assertRaisesRegex(RuntimeError, '渐变目标已改变'):
            await editor.show_loading(desktop, 6, warmup)
        desktop.gui.SendMessageTimeout.assert_called_once()
        transport.call.assert_called_once()
        editor.send.assert_not_awaited()
        process.stdin.close.assert_called_once()

    async def test_late_focus_lost_during_selection_read_blocks_loading(self):
        editor, desktop, transport, process, warmup = self.opening()

        def timed_out(*_):
            desktop.gui.GetForegroundWindow.return_value = 751
            raise self.message_error()

        def capture(*_, before_publish, **__):
            before_publish()
            desktop.gui.GetForegroundWindow.return_value = 332
            return {'target': desktop.menu_layer_context}

        desktop.gui.SendMessageTimeout.side_effect = timed_out
        transport.call.side_effect = capture
        with self.assertRaisesRegex(RuntimeError, '工作区未取得焦点'):
            await editor.show_loading(desktop, 6, warmup)
        desktop.gui.SendMessageTimeout.assert_called_once()
        transport.call.assert_called_once()
        editor.send.assert_not_awaited()
        process.stdin.close.assert_called_once()

    async def test_unrelated_win32_error_propagates_and_normal_handoff_needs_no_extra_read(self):
        from pywintypes import error
        editor, desktop, transport, process, warmup = self.opening()
        desktop.gui.SendMessageTimeout.side_effect = self.message_error(5)
        with self.assertRaises(error) as caught:
            await editor.show_loading(desktop, 6, warmup)
        self.assertEqual(caught.exception.winerror, 5)
        desktop.gui.SendMessageTimeout.assert_called_once()
        transport.call.assert_not_called()
        editor.send.assert_not_awaited()
        process.stdin.close.assert_called_once()

        editor, desktop, transport, _, warmup = self.opening()
        desktop.gui.SendMessageTimeout.side_effect = lambda *_: setattr(desktop.gui.GetForegroundWindow, 'return_value', 751)
        await editor.show_loading(desktop, 6, warmup)
        desktop.gui.SendMessageTimeout.assert_called_once()
        transport.call.assert_not_called()
        editor.send.assert_awaited_once()


class GradientMapMenuTargetTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        trial = patch.dict('os.environ', {'PX_MENU_GRADIENT_MAP_TRIAL': '1'})
        available = patch('backend.gradient_editor.require_available')
        trial.start(); self.addCleanup(trial.stop)
        available.start(); self.addCleanup(available.stop)

    def opening(self):
        target = {'session': 'map-host', 'document_id': 7, 'layer_ids': [9], 'active_layer_id': 9}
        # The menu froze a real single selection; its general status timestamp
        # expired while the user moved to the Map tool.
        snapshot = {**target, 'kind': 'adjustment', 'gradient_map': True,
                    'plugin_time_ms': time.time()*1000-4500}
        desktop = SimpleNamespace(visible=True, menu_epoch=6, target=75, hwnd=87, menu_layer_context=snapshot,
                                  panel_context=SimpleNamespace(current={'kind': 'layers'}),
                                  preview_input_guard=False, require_action_focus=Mock(), hide_if_epoch=Mock())
        transport = SimpleNamespace(call=Mock())
        bridge = SimpleNamespace(transport=transport, execute_gradient_map=AsyncMock(),
                                 _status_snapshot=lambda: {'photoshop_version': '24.0.1', 'uxp_version': '0.3.199',
                                                           'gradient_map_commit_available': True})
        root = self.enterContext(tempfile.TemporaryDirectory())
        editor = GradientEditor(SimpleNamespace(desktop=desktop, bridge=bridge, operation_lock=asyncio.Lock(), runtime=root))
        editor.prepare_window = AsyncMock(return_value=(SimpleNamespace(returncode=None, stdin=Mock()), 98))
        editor.show_loading = AsyncMock()
        editor.start_window = AsyncMock()
        gradient = {'kind': 'gradient', 'enabled': True, 'method': 'classic',
                    'stops': [{'rgb': rgb, 'location': loc, 'midpoint': 50, 'source': 'userStop'}
                              for rgb, loc in [([22, 44, 96], 0), ([244, 216, 138], 4096)]],
                    'opacity_stops': [{'location': loc, 'midpoint': 50, 'opacity': 100} for loc in (0, 4096)],
                    'options': {'reverse': False, 'dither': False, 'smoothness': 4096}}
        response = {'available': True, 'target': target, 'revision': 'map-'+'a'*32, 'history_id': 17, 'gradient': gradient}
        return editor, desktop, transport, target, response

    async def test_stale_map_grant_rechecks_the_original_selection_before_opening(self):
        editor, desktop, transport, target, response = self.opening()
        desktop.menu_layer_context['active_layer_id'] = None

        def inspect_target(operation, *, gradient_map_target, expected_session, before_publish):
            before_publish()
            self.assertEqual((operation, gradient_map_target, expected_session), ('inspect', target, target['session']))
            self.assertTrue(editor.app.operation_lock.locked())
            editor.prepare_window.assert_not_awaited()
            editor.show_loading.assert_not_awaited()
            return {'gradient_map': response}

        transport.call.side_effect = inspect_target
        await editor.open({'menu_epoch': 6}, map_edit=True)
        transport.call.assert_called_once()
        self.assertEqual(editor.target, target)
        self.assertEqual(editor.map_context['history_id'], 17)
        editor.start_window.assert_awaited_once()
        desktop.hide_if_epoch.assert_called_once_with(6, False)
        editor.app.bridge.execute_gradient_map.assert_not_awaited()

    async def test_shared_map_rechecks_selection_then_routes_one_apply_through_existing_write(self):
        editor, desktop, transport, target, response = self.opening()
        host = SimpleNamespace(pid=27)
        shared_hwnd = 98
        session = 'a'*32
        packets = []
        desktop.gui = SimpleNamespace(IsWindow=lambda hwnd: hwnd in (87,shared_hwnd),
                                      IsWindowVisible=lambda hwnd: hwnd in (87,shared_hwnd),
                                      GetWindow=lambda hwnd, relationship: 75,
                                      GetForegroundWindow=lambda: shared_hwnd)
        desktop._workspace_root = Mock(return_value=75)
        desktop._is_photoshop = Mock(return_value=True)
        desktop.input_focus = None
        desktop.input_language = None
        desktop.register_gradient_window = Mock(side_effect=lambda hwnd, owner:
                                                setattr(desktop, 'gradient_window', (hwnd, owner)))
        desktop.sync_native = Mock()
        editor.focus_loading_workspace = AsyncMock()

        def send(_, event):
            packets.append(event)
            reply = {**event, 'shared_dock': {**event['shared_dock'], 'hwnd':shared_hwnd}}
            kind = event['type']
            if kind == 'gradient.open':
                ipc.ingest(host, {**reply, 'type':'gradient.shared.ready', 'vertices':12})
            elif kind == 'gradient.arm':
                desktop.register_gradient_window.assert_called_once_with(shared_hwnd,75)
                self.assertEqual(transport.call.call_count, 2)
                ipc.ingest(host, {**reply, 'type':'gradient.shared.armed'})
            elif kind == 'gradient.state' and event['phase']=='closed':
                ipc.ingest(host, {**reply, 'type':'gradient.shared.closed'})
            return True

        ipc = SharedMapIpc(send, lambda *_a, **_kw: True, lambda _hwnd:True)
        ipc.attach(SharedMapHost(host, 87, host.pid, session))
        desktop.shared_map_available = lambda: ipc.supports(host)
        desktop.shared_map_unresolved = lambda: ipc.busy(host)
        async def start(owner, epoch, generation, draft, base, expected):
            self.assertEqual(expected, target)
            return await ipc.open(host,owner,28,epoch,generation,draft,base)
        desktop.open_shared_gradient_map = start
        transport.call.side_effect = [{'gradient_map':response},
                                      {'gradient_map':{**response, 'revision':'map-'+'b'*32}}]
        editor.app.broadcast = AsyncMock()
        editor.app.bridge.busy = False
        async def execute(payload, *, frozen_target, focus_guard, before_dispatch):
            self.assertEqual(frozen_target,target)
            self.assertEqual(payload['revision'],response['revision'])
            self.assertEqual(payload['history_id'],response['history_id'])
            self.assertEqual(payload['baseline'],response['gradient'])
            self.assertEqual(payload['gradient']['stops'][0]['rgb'],[50,60,70])
            focus_guard()
            await before_dispatch(frozen_target)
            return {'result':'{"verified":true}'}
        editor.app.bridge.execute_gradient_map.side_effect = execute
        await editor.open({'menu_epoch':6}, map_edit=True)
        editor.prepare_window.assert_not_awaited()
        editor.start_window.assert_not_awaited()
        desktop.hide_if_epoch.assert_called_once_with(6,False)
        draft = deepcopy(editor.base)
        draft['fill']['stops'][0]['rgb']=[50,60,70]
        applied={**packets[-1],'type':'gradient.apply','draft':draft,'pointerReleased':True}
        ipc.ingest(host,applied)
        ipc.ingest(host,applied)
        await asyncio.wait_for(editor.reader,2)
        editor.app.bridge.execute_gradient_map.assert_awaited_once()
        self.assertEqual(editor.phase,'closed')
        self.assertEqual(desktop.gradient_window,(0,0))
        self.assertFalse(ipc.busy(host))
        self.assertTrue(ipc.supports(host))

    async def test_selected_shared_route_never_reopens_child_after_ambiguous_delivery(self):
        editor, desktop, transport, _, response = self.opening()
        desktop.shared_map_available = lambda:True
        desktop.shared_map_unresolved = lambda:False
        desktop.open_shared_gradient_map = AsyncMock(side_effect=SharedMapTransportError('ambiguous send'))
        editor.focus_loading_workspace = AsyncMock()
        transport.call.return_value = {'gradient_map':response}
        with self.assertRaisesRegex(SharedMapTransportError,'ambiguous send'):
            await editor.open({'menu_epoch':6},map_edit=True)
        desktop.open_shared_gradient_map.assert_awaited_once()
        editor.prepare_window.assert_not_awaited()
        editor.start_window.assert_not_awaited()
        desktop.hide_if_epoch.assert_not_called()
        desktop.shared_map_available = lambda:False
        desktop.shared_map_unresolved = lambda:True
        with self.assertRaisesRegex(RuntimeError,'已打开的渐变窗口'):
            await editor.open({'menu_epoch':6},map_edit=True)
        desktop.open_shared_gradient_map.assert_awaited_once()
        editor.prepare_window.assert_not_awaited()

    async def test_unavailable_or_different_map_readback_does_not_open_a_window(self):
        for result in ({'available': False}, {'available': True, 'target': {'document_id': 99}}):
            with self.subTest(result=result):
                editor, desktop, transport, _, _ = self.opening()
                transport.call.return_value = {'gradient_map': result}
                with self.assertRaisesRegex(ValueError, '无法安全编辑'):
                    await editor.open({'menu_epoch': 6}, map_edit=True)
                transport.call.assert_called_once()
                editor.prepare_window.assert_not_awaited()
                desktop.hide_if_epoch.assert_not_called()

    async def test_original_map_menu_and_foreground_must_survive_the_read(self):
        changes = {
            'epoch': lambda desktop: setattr(desktop, 'menu_epoch', 7),
            'menu hwnd': lambda desktop: setattr(desktop, 'hwnd', 88),
            'owner': lambda desktop: setattr(desktop, 'target', 76),
            'session': lambda desktop: desktop.menu_layer_context.update(session='different-session'),
            'layer': lambda desktop: desktop.menu_layer_context.update(layer_ids=[10], active_layer_id=10),
            'foreground': lambda desktop: setattr(desktop.require_action_focus, 'side_effect', RuntimeError('focus changed')),
        }
        for label, change in changes.items():
            with self.subTest(change=label):
                editor, desktop, transport, _, response = self.opening()

                def inspect_target(*_, before_publish, **__):
                    before_publish()
                    change(desktop)
                    return {'gradient_map': response}

                transport.call.side_effect = inspect_target
                with self.assertRaisesRegex(RuntimeError, '工作区已改变|focus changed'):
                    await editor.open({'menu_epoch': 6}, map_edit=True)
                transport.call.assert_called_once()
                editor.prepare_window.assert_not_awaited()
                desktop.hide_if_epoch.assert_not_called()

    async def test_original_locked_map_does_not_get_the_map_read(self):
        editor, _, transport, _, _ = self.opening()
        editor.app.desktop.menu_layer_context['locked'] = True
        with self.assertRaisesRegex(ValueError, '未锁定渐变映射图层'):
            await editor.open({'menu_epoch': 6}, map_edit=True)
        transport.call.assert_not_called()

class GradientWindowLifecycleTests(unittest.IsolatedAsyncioTestCase):
    def bind_window(self, editor, process, hwnd=11, owner=12, epoch=4):
        editor.process, editor.hwnd, editor.owner = process, hwnd, owner
        editor.window = GradientWindow(process, hwnd, owner, epoch)
        return editor.window

    def overlay_opening(self):
        root=self.enterContext(tempfile.TemporaryDirectory())
        target={'session':'s','document_id':7,'active_layer_id':9,'layer_ids':[9]}
        snapshot={'revision':'effect-1','available':True,'target':target,
                  'gradient':deepcopy(BASE['fill']),'color':{'mode':'RGBColor','depth':8,'profile':None}}
        bridge=SimpleNamespace(transport=SimpleNamespace(call=Mock(return_value={'effect_gradient':snapshot})),
            _status_snapshot=lambda:{},busy=False,execute_shape=AsyncMock(),execute_gradient_effect=AsyncMock(
                return_value={'result':json.dumps({'verified':True})}))
        desktop=SimpleNamespace(visible=True,menu_epoch=6,target=75,hwnd=87,color_editor_active=False,
            menu_layer_context={**target,'plugin_time_ms':time.time()*1000},
            panel_context=SimpleNamespace(current={'kind':'layers'}),preview_input_guard=False,
            require_action_focus=Mock(),hide_if_epoch=Mock(),_workspace_root=lambda hwnd:75 if hwnd==75 else 0,
            gui=SimpleNamespace(IsWindow=lambda hwnd:hwnd==87,IsWindowVisible=lambda hwnd:hwnd==87,
                                GetWindow=Mock(return_value=75),GetForegroundWindow=Mock(return_value=75)))
        app=SimpleNamespace(desktop=desktop,operation_lock=asyncio.Lock(),runtime=root,bridge=bridge,
                            dispatch=AsyncMock(),broadcast=AsyncMock())
        editor=GradientEditor(app)
        editor.prepare_window=AsyncMock(return_value=(SimpleNamespace(stdin=Mock()),99))
        editor.show_loading=AsyncMock()
        editor.start_window=AsyncMock()
        editor.require_focus=Mock()
        editor.in_scope=Mock(return_value=True)
        return editor,target,snapshot

    async def test_multi_overlay_switch_persist_reopen_and_commit_from_unchanged_slot(self):
        editor,_,snapshot=self.overlay_opening()
        snapshot.update(overlays=[deepcopy(snapshot['gradient']),None,deepcopy(snapshot['gradient'])],
                        overlay_index=0,multi_edit=True)
        snapshot['overlays'][2]['options']['angle']=135
        editor.owns_window=Mock(return_value=True)
        async def switch(i):
            await editor.dispatch_window_event(SimpleNamespace(shared=False),{'type':'gradient.slot','index':i,'previous':editor.effect_index},None)
        with patch('backend.gradient_editor.require_available'):
            await editor.open({'menu_epoch':6},effect=True)
            draft=deepcopy(editor.base)
            draft['fill']['options']['angle']=73
            await editor.request('gradient.update',{'overlay_index':0,'draft':draft})
            with self.assertRaises(ValueError):await switch(1)
            await switch(2)
            self.assertEqual(editor.draft['fill']['options']['angle'],135)
            with self.assertRaises(ValueError):
                await editor.request('gradient.apply',{'overlay_index':0,'draft':draft})
            await editor.request('gradient.cancel',{'overlay_index':2,'draft':editor.draft})
            editor.app.bridge.execute_gradient_effect.assert_not_awaited()
            await editor.open({'menu_epoch':6},effect=True)
            self.assertEqual(editor.effect_index,2)
            await switch(0)
            self.assertEqual(editor.draft,draft)
            await switch(2)
            await editor.request('gradient.apply',{'overlay_index':2,'draft':editor.draft})
            await editor.task
        call=editor.app.bridge.execute_gradient_effect.await_args
        self.assertEqual(call.kwargs['effect_changes'],[{'index':0,'gradient':draft['fill']}])
        self.assertEqual(call.kwargs['effect_index'],2)
        self.assertFalse(editor.path.exists())

    async def test_overlay_order_only_restores_and_commits_original_ids(self):
        editor,_,snapshot=self.overlay_opening()
        snapshot.update(overlays=[deepcopy(snapshot['gradient']) for _ in range(3)],
                        overlay_index=0,multi_edit=True,reorder=True)
        snapshot['overlays'][1]['options']['angle']=135
        editor.owns_window=Mock(return_value=True)
        with patch('backend.gradient_editor.require_available'):
            await editor.open({'menu_epoch':6},effect=True)
            update={'overlay_index':0,'draft':editor.draft}
            for order in ([1,1,0],[0,1],[True,0,2],[-1,2,0],None):
                with self.assertRaises(ValueError):
                    await editor.request('gradient.update',{**update,'overlay_order':order})
            self.assertEqual(editor.effect_order,[])
            await editor.request('gradient.update',{**update,'overlay_order':[2,0,1]})
            await editor.dispatch_window_event(SimpleNamespace(shared=False),
                {'type':'gradient.slot','index':1,'previous':0},None)
            await editor.request('gradient.cancel',{'overlay_index':1,'draft':editor.draft})
            await editor.open({'menu_epoch':6},effect=True)
            self.assertEqual(editor.effect_index,1)
            self.assertEqual(editor.effect_order,[2,0,1])
            self.assertEqual(editor.draft,editor.base)
            await editor.request('gradient.apply',{'overlay_index':1,'draft':editor.draft})
            await editor.task
        call=editor.app.bridge.execute_gradient_effect.await_args
        self.assertEqual(call.kwargs['effect_order'],[2,0,1])
        self.assertEqual(call.kwargs['effect_index'],1)

    async def test_multi_overlay_preview_keeps_anchor_and_compares_the_whole_stack(self):
        from backend.mask_preview import MaskPreview
        editor,_,snapshot=self.overlay_opening()
        snapshot.update(overlays=[deepcopy(snapshot['gradient']),deepcopy(snapshot['gradient'])],
                        overlay_index=0,multi_edit=True,reorder=True)
        snapshot['overlays'][1]['options']['angle']=135
        with patch('backend.gradient_editor.require_available'):
            await editor.open({'menu_epoch':6},effect=True)
        preview=MaskPreview(6,editor.base)
        preview.multi_edit=preview.can_reorder=True
        preview.effect_index=0
        folder=Path(editor.app.runtime)
        preview.bind(folder,{'id':'c'*32,'session':'s','token':'local-test'})
        editor.preview,editor.phase,editor.live=preview,'preview',True
        editor.owns_window=Mock(return_value=True)
        for i,angle in enumerate((73,23)):
            if i:
                await editor.dispatch_window_event(SimpleNamespace(shared=False),
                    {'type':'gradient.slot','index':1,'previous':0},None)
            draft=deepcopy(editor.base)
            draft['fill']['options']['angle']=angle
            await editor.request('gradient.update',{'overlay_index':i,'draft':draft,'pointerReleased':True})
        def read():
            preview.publish()
            return json.loads((folder/('mask-preview-'+'c'*32+'.json')).read_bytes())
        prior=read()
        await editor.request('gradient.update',{'overlay_index':1,'draft':draft,'overlay_order':[1,0]})
        latest=read()
        self.assertGreater(latest['seq'],prior['seq'])
        self.assertEqual(latest['paint']['effect_order'],[1,0])
        self.assertEqual(latest['paint']['fill']['options']['angle'],73)
        self.assertEqual(latest['paint']['effect_changes'],[{'index':1,'gradient':draft['fill']}])
        await editor.compare_original(True)
        self.assertNotIn('effect_changes',read()['paint'])
        self.assertNotIn('effect_order',read()['paint'])
        self.assertEqual(read()['paint']['fill'],editor.effect_slots[0])
        await editor.compare_original(False)
        self.assertEqual(read()['paint'],latest['paint'])
        await editor.request('gradient.apply',{'overlay_index':1,'draft':draft})
        final=read()
        self.assertEqual(final['phase'],'commit')
        self.assertEqual(final['paint'],latest['paint'])

    async def test_overlay_opens_fixed_target_and_only_applies_through_the_effect_transaction(self):
        editor,target,_=self.overlay_opening()
        app=editor.app
        bridge=app.bridge
        with patch('backend.gradient_editor.require_available'):
            await editor.open({'menu_epoch':6},effect=True)
            bridge.transport.call.assert_called_once()
            call=bridge.transport.call.call_args
            self.assertEqual(call.args,('inspect',))
            self.assertEqual(call.kwargs['effect_gradient_target'],target)
            self.assertEqual(call.kwargs['expected_session'],target['session'])
            self.assertTrue(callable(call.kwargs['before_publish']))
            self.assertFalse(editor.live)
            self.assertFalse(editor.legacy_preview)
            self.assertEqual(editor.channel,'fill')
            draft=deepcopy(editor.base)
            draft['fill']['options']['angle']=70
            await editor.request('gradient.update',{'draft':draft,'pointerReleased':True})
            bridge.execute_gradient_effect.assert_not_awaited()
            self.assertTrue(editor.path.is_file())
            await editor.request('gradient.apply',{'draft':draft})
            await editor.task
        bridge.execute_gradient_effect.assert_awaited_once()
        call=bridge.execute_gradient_effect.await_args
        self.assertEqual(call.args,('effect-1',draft['fill']))
        self.assertEqual(call.kwargs['frozen_target'],target)
        bridge.execute_shape.assert_not_awaited()
        app.dispatch.assert_not_awaited()
        self.assertFalse(editor.path.exists())
        self.assertFalse(app.operation_lock.locked())

    async def test_fill_conversion_requires_fresh_source_and_starts_with_two_rows(self):
        for stale in (False,True):
            editor,target,snapshot=self.overlay_opening()
            app=editor.app
            app.desktop.color_editor_active=True
            app.desktop.menu_layer_context.update(gradient_invitation='convert',
                shape_editor={'revision':'shape-1','fill':BASE['fill']})
            snapshot.update(convert_fill_revision='old' if stale else 'shape-1',creating=True,
                stack=[dict(source=0,enabled=True,opacity=100,mode='normal')],overlays=[snapshot['gradient']])
            with patch('backend.gradient_editor.require_available'):
                opening=editor.open({'menu_epoch':6,'params':{'convert_fill':True}},effect=True)
                if stale:
                    with self.assertRaisesRegex(RuntimeError,'未能核对'):await opening
                    editor.start_window.assert_not_awaited()
                else:
                    await opening
                    self.assertEqual(editor.stack.rows,editor.stack.original*2)
                    self.assertIsNot(editor.stack.rows[0],editor.stack.rows[1])
                    self.assertEqual(editor.target,target)
                self.assertEqual(app.bridge.transport.call.call_args.kwargs['convert_fill_revision'],'shape-1')
                app.bridge.execute_gradient_effect.assert_not_awaited()
                app.bridge.execute_shape.assert_not_awaited()

    async def test_overlay_old_menu_reuses_one_authoritative_same_target_inspect(self):
        editor,target,response=self.overlay_opening()
        app=editor.app
        app.desktop.menu_layer_context.update(plugin_time_ms=time.time()*1000-258000,active_layer_id=None)

        def inspect(operation, *, effect_gradient_target, expected_session, before_publish):
            self.assertEqual((operation,effect_gradient_target,expected_session),('inspect',target,target['session']))
            self.assertTrue(app.operation_lock.locked())
            before_publish()
            return {'effect_gradient':response}

        app.bridge.transport.call.side_effect=inspect
        with patch('backend.gradient_editor.require_available'):
            await editor.open({'menu_epoch':6},effect=True)
        app.bridge.transport.call.assert_called_once()
        editor.start_window.assert_awaited_once()
        app.bridge.execute_gradient_effect.assert_not_awaited()
        self.assertEqual(editor.target,target)

    async def test_overlay_rejects_missing_or_explicitly_unavailable_menu_target_before_inspect(self):
        for patch_target in ({'layer_ids':[]},{'locked':True},{'background':True},
                             {'active_layer_id':10},{'session':None}):
            with self.subTest(patch_target=patch_target):
                editor,_,_=self.overlay_opening()
                editor.app.desktop.menu_layer_context.update(patch_target)
                with self.assertRaisesRegex(RuntimeError,'请选择一个未锁定'):
                    await editor.open({'menu_epoch':6},effect=True)
                editor.app.bridge.transport.call.assert_not_called()
                editor.prepare_window.assert_not_awaited()

    async def test_overlay_rejects_changed_menu_or_live_target_at_read_boundaries(self):
        for phase,change in (
            ('before',lambda desk: setattr(desk,'menu_epoch',desk.menu_epoch+1)),
            ('before',lambda desk: desk.gui.GetWindow.configure_mock(return_value=77)),
            ('after',lambda desk: setattr(desk,'target',77)),
            ('after',lambda desk: desk.gui.GetForegroundWindow.configure_mock(return_value=98)),
            ('after',lambda desk: desk.menu_layer_context.update(document_id=56)),
            ('after',lambda desk: desk.menu_layer_context.update(locked=True)),
        ):
            with self.subTest(phase=phase,change=change):
                editor,_,response=self.overlay_opening()
                app=editor.app

                def inspect(*args,before_publish,**kwargs):
                    if phase=='before':
                        change(app.desktop)
                    before_publish()
                    if phase=='after':
                        change(app.desktop)
                    return {'effect_gradient':response}

                app.bridge.transport.call.side_effect=inspect
                with patch('backend.gradient_editor.require_available'), self.assertRaises(RuntimeError):
                    await editor.open({'menu_epoch':6},effect=True)
                app.bridge.transport.call.assert_called_once()
                editor.start_window.assert_not_awaited()
                app.bridge.execute_gradient_effect.assert_not_awaited()

    async def test_overlay_cannot_open_from_negative_or_foreign_uxp_effect_inspection(self):
        for changed in ({'available':False},{'session':'other'},{'document_id':56},{'layer_ids':[10]}):
            with self.subTest(changed=changed):
                editor,target,response=self.overlay_opening()
                if 'available' in changed:
                    response.update(changed)
                else:
                    response['target']={**target,**changed}
                with patch('backend.gradient_editor.require_available'), self.assertRaisesRegex(RuntimeError,'没有可编辑'):
                    await editor.open({'menu_epoch':6},effect=True)
                editor.app.bridge.transport.call.assert_called_once()
                editor.start_window.assert_not_awaited()

    def test_gradient_overlay_journal_refuses_incomplete_or_wrong_target_receipts(self):
        with tempfile.TemporaryDirectory() as root:
            folder=Path(root)/'com.15100px.menu.offline-probe'/'PluginData'
            folder.mkdir(parents=True)
            journal=Path(root)/'pending.json'
            target={'session':'s','document_id':7,'active_layer_id':9,'layer_ids':[9]}
            record={'id':'a'*32,'session':'s','operation':'set_label'}
            PendingUxp(journal,root).begin({**record,'command':'gradient.effect','target':target},folder,'b'*32)
            pending=PendingUxp(journal,root)
            path=folder/('result-'+record['id']+'.json')
            completed={**record,'phase':'completed','schema':1}
            proof={'verified':True,'count':1,'placement_moves':0,'target':target}
            for bad in ({},{**proof,'target':{**target,'document_id':20}},{**proof,'count':True}):
                path.write_text(json.dumps({**completed,'result':bad}),'utf-8')
                self.assertIsNone(pending.read_result())
                self.assertTrue(pending.read_result(allow_unknown=True)['result_unknown'])
            uncertain={**record,'phase':'failed','schema':1,'result_unknown':True,
                       'error':'叠加渐变提交后无法确认一次撤销的历史状态'}
            path.write_text(json.dumps(uncertain),'utf-8')
            self.assertIsNone(PendingUxp(journal,root).read_result())
            restarted=PendingUxp(journal,root)
            self.assertEqual(restarted.read_result(allow_unknown=True),uncertain)
            self.assertTrue(restarted.snapshot()['active'])
            path.write_text(json.dumps({**completed,'result':proof}),'utf-8')
            self.assertEqual(pending.read_result()['result'],proof)

    async def test_cancel_invalidates_view_update_already_waiting_for_the_editor(self):
        editor = GradientEditor(SimpleNamespace())
        editor.phase = 'editing'
        editor.save = AsyncMock()
        async with editor.lock:
            task = asyncio.create_task(editor.request('gradient.update', {}, view_generation=0))
            await asyncio.sleep(0)
            editor.view_generation += 1
            editor.cancel_requested = True
        await task
        editor.save.assert_not_awaited()

    async def test_draft_burst_and_release_persist_only_the_last_value(self):
        editor = GradientEditor(SimpleNamespace())
        with tempfile.TemporaryDirectory() as folder:
            editor.path = Path(folder)/'draft.json'
            editor.draft = {}
            for i in range(10):await editor.save({'value':i})
            self.assertFalse(editor.path.exists())
            await asyncio.sleep(.45)
            self.assertEqual(json.loads(editor.path.read_text()),{'value':9})
            await editor.save({'value':10})
            await editor.flush_draft()
            self.assertEqual(json.loads(editor.path.read_text()),{'value':10})
            self.assertIsNone(editor.draft_timer)

    async def test_compare_uses_one_preview_without_changing_the_draft(self):
        editor = GradientEditor(SimpleNamespace())
        editor.phase, editor.live = 'preview', True
        preview = editor.preview = Mock()
        editor.base, editor.draft = deepcopy(BASE), deepcopy(BASE)
        editor.draft['fill']['options']['angle'] = 49
        saved = deepcopy(editor.draft)
        editor.revision = 'verified:2'
        editor.in_scope = Mock(return_value=True)
        editor.require_focus = Mock()
        await editor.compare_original(True)
        await editor.compare_original(True)
        preview.update.assert_called_once_with({**BASE, 'revision':'verified:2'}, immediate=True)
        editor.in_scope.return_value = False
        await editor.compare_original(False)
        self.assertTrue(editor.compare_release_pending)
        editor.in_scope.return_value = True
        await editor.compare_original(False)
        preview.update.assert_called_with({**saved, 'revision':'verified:2'}, immediate=True)
        self.assertEqual(preview.update.call_count, 2)
        self.assertIsNone(editor.compared_preview)
        self.assertFalse(editor.compare_release_pending)
        self.assertEqual(editor.draft, saved)
        self.assertEqual(editor.base, BASE)

    async def test_frame_suspends_the_preview_current_after_an_inflight_update(self):
        editor = GradientEditor(SimpleNamespace(operation_lock=asyncio.Lock(), bridge=SimpleNamespace(busy=False)))
        editor.owns_overlay = Mock(return_value=True)
        editor.send = AsyncMock()
        original = editor.preview = Mock()
        editor.phase = 'preview'
        replaced = asyncio.Event()

        async def finish():
            await replaced.wait()
            editor.phase, editor.preview = 'editing', None

        async with editor.lock:
            suspended = asyncio.create_task(editor.suspend_for_frame(12))
            await asyncio.sleep(0)
            current = editor.preview = Mock()
            current.cancel.side_effect = replaced.set
            editor.task = asyncio.create_task(finish())
        await asyncio.wait_for(suspended, 1)
        original.cancel.assert_not_called()
        current.cancel.assert_called_once_with()
        self.assertTrue(editor.resume_preview_after_view)

    async def test_shared_offer_requires_opt_in_and_host_capability(self):
        desktop = SimpleNamespace(settings={'gradient_direct_overlay':True}, hwnd=1, visible=True,
                                  menu_epoch=4, target=11, color_editor_active=True,
                                  menu_layer_context=None, layer_context=None,
                                  shared_gradient_offer=True, _send_menu_event=Mock(return_value=True))
        editor = GradientEditor(SimpleNamespace(desktop=desktop, bridge=Mock()))
        editor.app.bridge._status_snapshot.return_value = {}
        editor.window_key = Mock(return_value=(11, 20, 1, 'cpu'))
        process = SimpleNamespace(returncode=None, stdin=Mock(drain=AsyncMock()))
        editor.prepare_window = AsyncMock(return_value=(process, 12))

        with patch.dict('os.environ', {'PX_MENU_SHARED_GRADIENT_OFFER_TRIAL':'0'}):
            await editor.offer(4)
        desktop._send_menu_event.assert_not_called()
        self.assertEqual(json.loads(process.stdin.write.call_args.args[0])['type'],'gradient.offer')

        editor.standby = None
        with patch.dict('os.environ', {'PX_MENU_SHARED_GRADIENT_OFFER_TRIAL':'1'}):
            desktop.shared_gradient_offer = False
            await editor.offer(4)
            desktop._send_menu_event.assert_not_called()
            editor.standby = None
            editor.prewarm(desktop, 11)
            self.assertIsNotNone(editor.standby)
            await editor.standby[1]
            editor.standby = None
            desktop.shared_gradient_offer = True
            editor.prepare_window.reset_mock()
            editor.prewarm(desktop, 11)
            await editor.offer(3)
            desktop._send_menu_event.assert_not_called()
            await editor.offer(4, 'stroke')
            desktop._send_menu_event.assert_called_once_with({
                'type':'gradient.offer.shared','epoch':4,'owner':11,'channel':'stroke',
                'theme':'dark-gray','font':'small'})
            editor.prepare_window.assert_not_awaited()

            await editor.offer(4, 'stroke', legacy=True)
            editor.prepare_window.assert_awaited_once_with(desktop,11)
            desktop._send_menu_event.assert_called_once()
            self.assertEqual(json.loads(process.stdin.write.call_args.args[0])['type'],'gradient.offer')

            desktop._send_menu_event.return_value = False
            process.stdin.write.reset_mock()
            await editor.offer(4)
            self.assertEqual(json.loads(process.stdin.write.call_args.args[0])['type'],'gradient.offer')

    async def test_offer_recovers_after_preparation_fails_or_is_cancelled(self):
        desktop = SimpleNamespace(settings={'gradient_direct_overlay':True}, hwnd=1, visible=True,
                                  menu_epoch=4, target=11, color_editor_active=True,
                                  menu_layer_context=None, layer_context=None)
        editor = GradientEditor(SimpleNamespace(desktop=desktop, bridge=Mock()))
        editor.app.bridge._status_snapshot.return_value = {}
        editor.window_key = Mock(return_value=(11, 20, 1, 'cpu'))
        process = SimpleNamespace(returncode=None, stdin=Mock(drain=AsyncMock()))
        editor.prepare_window = AsyncMock(side_effect=[OSError('launch failed'), (process, 12)])
        with self.assertLogs(level='WARNING'):
            await editor.offer(4)
        await editor.offer(4)
        process.stdin.write.assert_called_once()
        self.assertEqual(editor.prepare_window.await_count, 2)
        cancelled = asyncio.get_running_loop().create_future()
        cancelled.cancel()
        editor.standby = editor.window_key(desktop, 11), cancelled
        editor.prepare_window = AsyncMock(return_value=(process, 12))
        editor.prewarm(desktop, 11)
        await editor.standby[1]
        editor.prepare_window.assert_awaited_once_with(desktop, 11)

    async def test_stale_overlay_releases_only_its_own_window_after_confirmed_failure(self):
        from backend.uxp_bridge import UxpRequestFailed, UxpResultUnknown
        message = 'Error: 叠加渐变目标已改变'
        for case in ('stale','unknown','local','readback','applying','dirty','reopened','new-target','other'):
            with self.subTest(case=case):
                editor = GradientEditor(SimpleNamespace())
                self.bind_window(editor, SimpleNamespace(stdin=Mock()))
                editor.phase = 'applying' if case=='applying' else 'preview'
                editor.effect_target = case!='other'
                editor.draft_dirty = True
                async def flush():
                    self.assertEqual(editor.phase, 'error')
                    editor.draft_dirty = case=='dirty'
                    if case=='reopened': editor.window = object()
                    if case=='new-target': editor.target = {}
                editor.flush_draft = AsyncMock(side_effect=flush)
                error = {'unknown': UxpResultUnknown, 'local': RuntimeError}.get(case,UxpRequestFailed)
                await editor.failed(error('readback' if case=='readback' else message))
                editor.flush_draft.assert_awaited_once()
                self.assertEqual(editor.phase, 'closed' if case=='stale' else 'error')
                self.assertEqual(editor.message, 'readback' if case=='readback' else message)

    async def test_late_drag_and_apply_preserve_preview_failure_and_allow_escape(self):
        editor = GradientEditor(SimpleNamespace())
        window = self.bind_window(editor, SimpleNamespace(stdin=Mock()))
        editor.flush_draft = AsyncMock()
        editor.send_state = AsyncMock()
        await editor.failed(RuntimeError('Error: Fill or stroke preview readback mismatch'))
        self.assertIn('读回值不符', editor.message)
        for message in (editor.message, '预览回滚结果待核对'):
            editor.message = message
            for action in ('gradient.update', 'gradient.apply'):
                with self.assertLogs(level='WARNING'):
                    await editor.dispatch_window_event(window, {'type': action}, None)
                self.assertEqual((editor.phase, editor.message), ('error', message))
                editor.send_state.assert_awaited_with(ack=True)
        editor.flush_draft.assert_awaited_once()
        await editor.dispatch_window_event(window, {'type': 'gradient.cancel'}, None)
        self.assertEqual(editor.phase, 'closed')

    async def test_slow_gradient_frame_keeps_pending_view_and_next_edit(self):
        editor = GradientEditor(SimpleNamespace())
        window = self.bind_window(editor, SimpleNamespace(stdin=Mock()))
        editor.phase = 'preview'
        editor.preview = Mock()
        editor.compare_original = AsyncMock()
        pending = asyncio.get_running_loop().create_future()
        try:
            with self.assertLogs(level='WARNING') as logs:
                same = await editor.dispatch_window_event(window, {
                    'type':'menu.stall', 'total_ms':219, 'pump_ms':219}, pending)
            self.assertIn('pump_ms=219', logs.output[0])
            self.assertIs(same, pending)
            for event in ({'type':'graphics'}, {'type':'gradient.compare', 'active':True}):
                self.assertIs(await editor.dispatch_window_event(window, event, pending), pending)
            editor.compare_original.assert_awaited_once_with(True)
            self.assertFalse(pending.done())
            editor.preview.cancel.assert_not_called()
            with self.assertRaises(ValueError):
                await editor.dispatch_window_event(window, {'type':'menu.invalid'}, None)
        finally:
            pending.cancel()

    async def test_window_exit_preserves_pending_close_and_apply(self):
        for phase in ('closing', 'applying'):
            with self.subTest(phase=phase):
                desktop = SimpleNamespace(sync_native=Mock(), input_focus=Mock(), gradient_window=(11, 12))
                editor = GradientEditor(SimpleNamespace(desktop=desktop))
                editor.phase = phase
                editor.preview = Mock()
                process = SimpleNamespace(stdout=SimpleNamespace(readline=AsyncMock(return_value=b'')), stdin=Mock())
                window = self.bind_window(editor, process)
                await editor.read_window(window)
                process.stdin.close.assert_called_once()
                self.assertEqual(desktop.gradient_window, (0, 0))
                desktop.sync_native.assert_called_once()
                self.assertIsNone(editor.window)
                editor.preview.cancel.assert_not_called()
                editor.app.desktop.input_focus.refresh.assert_called_once()
                self.assertEqual(editor.phase, phase)
                self.assertIsNone(editor.hwnd)

    async def test_late_window_event_and_eof_leave_reused_hwnd_with_current_editor(self):
        desktop = SimpleNamespace(sync_native=Mock(), input_focus=Mock(), gradient_window=(11, 12))
        editor = GradientEditor(SimpleNamespace(desktop=desktop))
        started, release = asyncio.Event(), asyncio.Event()

        async def read_old_event():
            started.set()
            await release.wait()
            return b'{"type":"gradient.apply"}'

        old_process = SimpleNamespace(stdout=SimpleNamespace(readline=read_old_event), stdin=Mock())
        old_window = self.bind_window(editor, old_process)
        editor.request = AsyncMock()
        editor.flush_draft = AsyncMock()
        reader = asyncio.create_task(editor.read_window(old_window))
        await asyncio.wait_for(started.wait(), 1)
        new_process = SimpleNamespace(stdin=Mock())
        new_window = self.bind_window(editor, new_process, epoch=5)
        editor.view_generation = 10
        editor.phase = 'preview'
        editor.preview = Mock()
        release.set()
        await asyncio.wait_for(reader, 1)

        old_process.stdin.close.assert_called_once()
        new_process.stdin.close.assert_not_called()
        editor.request.assert_not_awaited()
        editor.flush_draft.assert_not_awaited()
        editor.preview.cancel.assert_not_called()
        desktop.sync_native.assert_not_called()
        desktop.input_focus.refresh.assert_not_called()
        self.assertEqual(desktop.gradient_window, (11, 12))
        self.assertIs(editor.window, new_window)
        self.assertEqual(editor.hwnd, 11)
        self.assertEqual(editor.phase, 'preview')
        self.assertEqual(editor.view_generation, 10)

    async def test_window_eof_leaves_inflight_local_apply_awaiting_terminal(self):
        desktop = SimpleNamespace(sync_native=Mock(), input_focus=None, gradient_window=(11, 12))
        editor = GradientEditor(SimpleNamespace(desktop=desktop))
        process = SimpleNamespace(stdout=SimpleNamespace(readline=AsyncMock(return_value=b'')), stdin=Mock())
        window = self.bind_window(editor, process)
        editor.phase = 'applying'
        terminal = asyncio.Event()

        async def confirm_apply():
            await terminal.wait()
            editor.phase = 'closed'

        editor.task = asyncio.create_task(confirm_apply())
        try:
            await editor.read_window(window)
            self.assertEqual(editor.phase, 'applying')
            self.assertFalse(editor.task.done())
            self.assertEqual(desktop.gradient_window, (0, 0))
            self.assertIsNone(editor.hwnd)
        finally:
            terminal.set()
            await asyncio.wait_for(editor.task, 1)
        self.assertEqual(editor.phase, 'closed')

    async def test_late_pipe_error_closes_only_the_original_transport(self):
        editor = GradientEditor(None)
        started, release = asyncio.Event(), asyncio.Event()

        async def fail_old_drain():
            started.set()
            await release.wait()
            raise BrokenPipeError

        old_process = SimpleNamespace(stdin=Mock(drain=fail_old_drain), returncode=None)
        self.bind_window(editor, old_process)
        send = asyncio.create_task(editor.send({'type':'gradient.state'}))
        await asyncio.wait_for(started.wait(), 1)
        new_process = SimpleNamespace(stdin=Mock(), returncode=None)
        new_window = self.bind_window(editor, new_process, epoch=5)
        editor.preview = Mock()
        release.set()
        await asyncio.wait_for(send, 1)

        old_process.stdin.close.assert_called_once()
        new_process.stdin.close.assert_not_called()
        editor.preview.cancel.assert_not_called()
        self.assertIs(editor.window, new_window)

    async def test_tint_follows_only_the_verified_target(self):
        target = {'session':'s','document_id':2,'layer_ids':[4]}
        desktop = SimpleNamespace(layer_context={**target,'plugin_time_ms':1})
        editor = GradientEditor(SimpleNamespace(desktop=desktop))
        editor.target = target
        editor.phase = 'editing'
        window = self.bind_window(editor, SimpleNamespace(returncode=None))
        editor.send = AsyncMock()
        contexts = iter(({}, {}, {**desktop.layer_context,'document_id':3}))
        async def step(_):
            desktop.layer_context = next(contexts,None)
            if desktop.layer_context is None:
                editor.process.returncode = 0
            elif not desktop.layer_context and editor.send.await_count==2:
                editor.phase = 'preview'
                editor.preview = object()
        with (patch('backend.gradient_editor.fresh',side_effect=bool),
              patch('backend.gradient_editor.asyncio.sleep',side_effect=step)):
            await editor.watch_tint_target(window)
        self.assertEqual([c.args[0]['verified'] for c in editor.send.await_args_list],[True,False,True,False])

    async def test_opening_view_waits_for_editor_setup(self):
        desktop = SimpleNamespace(sync_native=Mock(), input_focus=None, gradient_window=(11, 12))
        editor = GradientEditor(SimpleNamespace(desktop=desktop))
        event = {'type':'gradient.view','serial':1,'refresh':False,'entering':True}
        process = SimpleNamespace(stdout=SimpleNamespace(readline=AsyncMock(side_effect=[json.dumps(event).encode(), b''])), stdin=Mock())
        window = self.bind_window(editor, process)
        editor.request_view = AsyncMock()
        async with editor.lock:
            reader = asyncio.create_task(editor.read_window(window))
            await asyncio.sleep(0)
            editor.request_view.assert_not_awaited()
        await reader
        editor.request_view.assert_awaited_once_with(event)

    async def test_unavailable_overlay_saves_draft_and_closes_without_mode_fallback(self):
        app = SimpleNamespace(desktop=SimpleNamespace(sync_native=Mock(), input_focus=None, _send_menu_event=Mock(), menu_epoch=43, gradient_window=(11, 12)))
        event = {'type':'gradient.unavailable','message':'画布空间不足','draft':deepcopy(BASE)}
        stream = AsyncMock(side_effect=[json.dumps(event).encode(), b''])
        process = SimpleNamespace(stdout=SimpleNamespace(readline=stream), stdin=Mock())
        editor = GradientEditor(app)
        window = self.bind_window(editor, process, epoch=42)
        editor.send = AsyncMock()
        editor.request = AsyncMock()
        await editor.read_window(window)
        editor.request.assert_awaited_once_with('gradient.cancel', event)
        self.assertEqual(app.desktop._send_menu_event.call_args.args[0]['epoch'], 42)
        self.assertEqual(editor.message, '画布空间不足')

    async def test_cancel_does_not_wait_for_view_read_or_resume_preview(self):
        desktop = SimpleNamespace(sync_native=Mock(), input_focus=None, gradient_window=(11, 12))
        editor = GradientEditor(SimpleNamespace(desktop=desktop, operation_lock=asyncio.Lock()))
        editor.phase = 'editing'
        editor.base, editor.draft = {}, {'edited': True}
        editor.require_focus = Mock()
        read_started, release_read, closed = asyncio.Event(), asyncio.Event(), asyncio.Event()

        async def read_view():
            read_started.set()
            await release_read.wait()
            return {'tool':'moveTool'}

        async def stream():
            yield b'{"type":"gradient.view","serial":1,"refresh":true}'
            await read_started.wait()
            yield b'{"type":"gradient.cancel"}'
            await closed.wait()
            yield b''

        async def send(event):
            if event.get('phase') == 'closed':
                closed.set()

        editor.read_view = read_view
        editor.send = AsyncMock(side_effect=send)
        editor.request = AsyncMock(wraps=editor.request)
        events = stream()
        process = SimpleNamespace(stdout=SimpleNamespace(readline=lambda:anext(events)), stdin=Mock())
        window = self.bind_window(editor, process)
        with patch('backend.gradient_editor.require_available'):
            task = asyncio.create_task(editor.read_window(window))
            try:
                await asyncio.wait_for(closed.wait(), 1)
                self.assertFalse(release_read.is_set())
            finally:
                release_read.set()
                await asyncio.wait_for(task, 1)
        editor.request.assert_awaited_once_with('gradient.cancel', {'type':'gradient.cancel'})

    async def test_verified_rollback_refreshes_host_revision_without_replacing_draft_identity(self):
        shape = {**deepcopy(BASE), 'available':True, 'revision':'fresh:2', 'baseline':'raw-original'}
        call = Mock(return_value={'shape_editor':shape, 'gradient_target':{'document_id':5}})
        editor = GradientEditor(SimpleNamespace(bridge=SimpleNamespace(transport=SimpleNamespace(call=call))))
        editor.base = deepcopy(BASE)
        editor.draft = deepcopy(BASE)
        editor.target = {'document_id':5}
        editor.baseline = 'raw-original'
        editor.revision = BASE['revision']
        editor.require_focus = Mock()
        editor.hwnd = 1
        editor.phase = 'preview'
        await editor.finished({'result':json.dumps({'verified':True,'cancelled':True,'rollback_verified':True})})
        await editor.refresh_restored_revision()
        self.assertEqual(editor.revision, 'fresh:2')
        self.assertEqual(editor.base['revision'], BASE['revision'])
        self.assertEqual(editor.draft['revision'], BASE['revision'])
        self.assertFalse(editor.refresh_revision)
        editor.phase = 'preview'
        editor.preview = Mock()
        editor.in_scope = Mock(return_value=True)
        editor.save = AsyncMock()
        value = deepcopy(BASE)
        value['fill']['options']['angle'] = 25
        await editor.request('gradient.update', {'draft':value})
        editor.preview.update.assert_called_once_with({**value,'revision':'fresh:2'}, commit=False, immediate=True)

    async def test_legacy_revision_refresh_checks_handoff_before_and_after_inspect(self):
        call = Mock(return_value={})
        editor = GradientEditor(SimpleNamespace(bridge=SimpleNamespace(transport=SimpleNamespace(call=call))))
        editor.legacy_preview = editor.refresh_revision = True
        editor.require_focus = Mock()
        editor.await_preview_scope = Mock(side_effect=[False, True, False])
        with self.assertRaisesRegex(RuntimeError, '前台'):
            await editor.refresh_restored_revision()
        call.assert_not_called()
        with self.assertRaisesRegex(RuntimeError, '前台'):
            await editor.refresh_restored_revision()
        call.assert_called_once_with('inspect', shape_inspect=True, gradient_details=True)
        editor.require_focus.assert_called_once()
        self.assertTrue(editor.refresh_revision)

    async def test_revision_refresh_refuses_external_changes_and_target_switches(self):
        shape = {**deepcopy(BASE), 'available':True, 'revision':'fresh:2', 'baseline':'raw-original'}
        target = {'document_id':5}
        call = Mock()
        editor = GradientEditor(SimpleNamespace(bridge=SimpleNamespace(transport=SimpleNamespace(call=call))))
        editor.base, editor.target = deepcopy(BASE), target
        editor.baseline, editor.revision = 'raw-original', BASE['revision']
        editor.require_focus = Mock()
        editor.refresh_revision = True
        changed = deepcopy(shape)
        changed['fill']['options']['angle'] = 90
        for observed, actual in (({**shape,'baseline':'external'}, target),
                                 (shape, {'document_id':6}), (changed, target)):
            call.return_value = {'shape_editor':observed, 'gradient_target':actual}
            with self.assertRaises(RuntimeError):
                await editor.refresh_restored_revision()
            self.assertTrue(editor.refresh_revision)
            self.assertEqual(editor.revision, BASE['revision'])

    async def test_only_transient_com_rejection_retries_the_view(self):
        editor = GradientEditor(SimpleNamespace(operation_lock=asyncio.Lock()))
        editor.phase = 'editing'
        editor.require_focus = Mock()
        editor.send = AsyncMock()
        busy = OSError('Photoshop is busy')
        busy.hresult = -2147417846
        view = {'tool':'moveTool'}
        editor.read_view = AsyncMock(side_effect=[busy, view, RuntimeError('target changed')])
        with patch('backend.gradient_editor.require_available'):
            await editor.request_view({'serial':1,'refresh':False,'entering':True})
            busy_result = editor.send.await_args.args[0]
            self.assertTrue(busy_result['retry'])
            self.assertIsNone(busy_result['view'])
            await editor.request_view({'serial':2,'refresh':True,'entering':True})
            self.assertEqual(editor.send.await_args.args[0]['view'], view)
            await editor.request_view({'serial':3,'refresh':True})
            self.assertNotIn('retry', editor.send.await_args.args[0])
            self.assertIsNone(editor.send.await_args.args[0]['view'])

    async def test_com_unavailable_uses_view_from_the_single_owned_uxp_host(self):
        target={'session':'selected-uxp','document_id':3,'active_layer_id':7,'layer_ids':[7]}
        view={'matrix':[1,0,0,1,0,0],'viewport':[100,100,800,600],
              'document':[700,500],'layer':None,'tool':'moveTool'}
        from backend.photoshop_com_default import PhotoshopComUnavailable
        unavailable=PhotoshopComUnavailable('Operation unavailable')
        transport=SimpleNamespace(observe=Mock(return_value=(None,{'session':target['session']})),
                                  call=Mock(return_value={'session':target['session'],'gradient_view':view}))
        bridge=SimpleNamespace(executor=None,transport=transport,_application=Mock(side_effect=unavailable))
        editor=GradientEditor(SimpleNamespace(bridge=bridge))
        editor.target,editor.owner=target,777
        editor.require_focus=Mock()
        process=SimpleNamespace(GetWindowThreadProcessId=lambda hwnd:(4,9))
        with patch.dict(sys.modules,win32process=process), patch('backend.gradient_editor.photoshop_process_ids') as pids, \
                patch('backend.gradient_editor.ComCall.isolated',side_effect=unavailable) as attach:
            pids.return_value=(9,)
            self.assertEqual(await editor.read_view(),view)
            attach.assert_called_once_with('view',9,timeout=.75)
            transport.call.assert_called_once_with('inspect',gradient_view_target=target,expected_session=target['session'],timeout=1.5)
            transport.call.reset_mock()
            transport.observe.return_value[1]['probe_version']='0.3.110'
            attach.reset_mock()
            self.assertEqual(await editor.read_view(),view)
            attach.assert_not_called()
            transport.call.assert_called_once_with('inspect',gradient_view_target=target,expected_session=target['session'],timeout=1.5)
            transport.call.reset_mock()
            self.assertEqual(await editor.read_view(focus_return=True),view)
            attach.assert_not_called()
            transport.call.assert_called_once_with('inspect',gradient_view_target=target,expected_session=target['session'],timeout=1.5)
            transport.call.reset_mock()
            pids.return_value=(9,12)
            with self.assertRaisesRegex(RuntimeError,'唯一'):
                await editor.read_view()
            transport.call.assert_not_called()

    async def test_paused_release_reads_uxp_and_restores_only_a_temporary_tool(self):
        target={'session':'s','document_id':3,'active_layer_id':7,'layer_ids':[7]}
        view={'matrix':[0,-1,1,0,0,0],'viewport':[100,100,800,600],
              'document':[700,500],'layer':None,'tool':'moveTool'}
        transport=SimpleNamespace(observe=Mock(return_value=(None,{'session':'s','probe_version':'0.3.233'})),
                                  call=Mock(return_value={'session':'s','gradient_view':view}))
        bridge=SimpleNamespace(executor=None,transport=transport,restore_gradient_tool=AsyncMock(return_value=view))
        editor=GradientEditor(SimpleNamespace(bridge=bridge))
        editor.target,editor.owner,editor.overlay_tool=target,777,'moveTool'
        editor.legacy_preview=editor.refresh_revision=True
        editor.require_focus=Mock()
        editor.phase='editing'
        process=SimpleNamespace(GetWindowThreadProcessId=lambda hwnd:(4,9))
        with patch.dict(sys.modules,win32process=process,win32api=SimpleNamespace(GetAsyncKeyState=lambda k:0)), \
                patch('backend.gradient_editor.photoshop_process_ids',return_value=(9,)), \
                patch('backend.gradient_editor.ComCall.isolated') as attach:
            self.assertEqual(await editor.read_view('moveTool'),view)
            bridge.restore_gradient_tool.assert_not_awaited()
            transport.call.reset_mock()
            self.assertEqual(await editor.read_view('moveTool',zoom_tap=True),view)
            transport.call.assert_not_called()
            bridge.restore_gradient_tool.assert_awaited_once()
            bridge.restore_gradient_tool.await_args.args[3]()
            bridge.restore_gradient_tool.reset_mock()
            transport.call.return_value={'session':'s','gradient_view':{**view,'tool':'zoomTool'}}
            self.assertEqual(await editor.read_view('moveTool'),view)
            args=bridge.restore_gradient_tool.await_args.args
            self.assertEqual(args[:3],(target,'zoomTool','moveTool'))
            args[3]()
            editor.view_generation+=1
            with self.assertRaises(RuntimeError):args[3]()
            attach.assert_not_called()

    async def test_clean_draft_zoom_release_uses_guarded_uxp_without_com(self):
        target={'session':'s','document_id':3,'active_layer_id':7,'layer_ids':[7]}
        view={'matrix':[1,0,0,1,0,0],'viewport':[100,100,800,600],
              'document':[700,500],'layer':None,'tool':'moveTool'}
        transport=SimpleNamespace(observe=Mock(return_value=(None,{'session':'s','probe_version':'0.3.266'})),
                                  call=Mock(return_value={'session':'s','gradient_view':view}))
        bridge=SimpleNamespace(executor=None,transport=transport,restore_gradient_tool=AsyncMock(return_value=view))
        editor=GradientEditor(SimpleNamespace(bridge=bridge))
        editor.target,editor.owner,editor.overlay_tool=target,777,'moveTool'
        editor.legacy_preview=True
        editor.require_focus=Mock()
        editor.phase='editing'
        process=SimpleNamespace(GetWindowThreadProcessId=lambda hwnd:(4,9))
        keys=Mock(return_value=0)
        with patch.dict(sys.modules,win32process=process,win32api=SimpleNamespace(GetAsyncKeyState=keys)), \
                patch('backend.gradient_editor.photoshop_process_ids',return_value=(9,)) as pids, \
                patch('backend.gradient_editor.ComCall.isolated') as attach:
            self.assertFalse(editor.refresh_revision)
            self.assertEqual(await editor.read_view('moveTool'),view)
            bridge.restore_gradient_tool.assert_not_awaited()
            self.assertEqual(await editor.read_view('moveTool',zoom_tap=True),view)
            guard=bridge.restore_gradient_tool.await_args.args[3]
            guard()
            keys.return_value=0x8000
            with self.assertRaises(RuntimeError):await editor.read_view('moveTool',zoom_tap=True)
            keys.return_value=0
            pids.return_value=(10,)
            with self.assertRaises(RuntimeError):guard()
            pids.return_value=(9,)
            editor.target=dict(target)
            with self.assertRaises(RuntimeError):guard()
            bridge.restore_gradient_tool.assert_awaited_once()
            attach.assert_not_called()

    async def test_paused_fit_only_reuses_confirmed_matching_view(self):
        editor=GradientEditor(SimpleNamespace())
        editor.phase='editing'
        editor.target={'session':'s','document_id':3,'active_layer_id':7,'layer_ids':[7]}
        editor.overlay_tool='moveTool'
        editor.refresh_revision=True
        editor.send=AsyncMock()
        editor.in_scope=Mock(return_value=True)
        view={'matrix':[0,-1,1,0,0,0],'viewport':[100,100,800,600],
              'document':[700,500],'layer':None,'tool':'moveTool'}
        frame=SimpleNamespace(gradient_target=editor.target,gradient_view=view)
        await editor.finish_frame(frame)
        self.assertEqual(editor.send.await_args.args[0]['view'],view)
        for target,actual in (({**editor.target,'session':'old'},view),(editor.target,{}),
                (editor.target,{**view,'tool':'zoomTool'}),(editor.target,{**view,'matrix':[0]*6})):
            await editor.finish_frame(SimpleNamespace(gradient_target=target,gradient_view=actual))
            self.assertEqual(editor.send.await_args.args[0],{'type':'gradient.focus','active':False})

    async def test_temporary_hand_tool_keeps_overlay_but_settled_tool_change_closes_it(self):
        editor = GradientEditor(SimpleNamespace(operation_lock=asyncio.Lock()))
        editor.phase = 'editing'
        editor.require_focus = Mock()
        editor.send = AsyncMock()
        editor.request = AsyncMock()
        editor.read_view = AsyncMock(side_effect=[
            {'tool':'moveTool'}, {'tool':'rotateTool'}, {'tool':'cropTool'},
        ])
        with patch('backend.gradient_editor.require_available'):
            await editor.request_view({'serial':1,'refresh':False,'entering':True})
            await editor.request_view({'serial':2,'refresh':True,'tracking':True})
            self.assertEqual(editor.send.await_args.args[0],{'type':'gradient.view','serial':2,'tracking':True})
            self.assertEqual(editor.read_view.await_count,1)
            await editor.request_view({'serial':3,'refresh':True})
            self.assertEqual(editor.send.await_args.args[0]['view']['tool'],'rotateTool')
            await editor.request_view({'serial':4,'refresh':True})
        self.assertEqual(editor.send.await_args.args[0],{'type':'gradient.view','serial':4,'tool_changed':True})
        editor.request.assert_not_awaited()

    async def test_view_motion_resumes_live_draft_only_after_settling(self):
        app = SimpleNamespace(operation_lock=asyncio.Lock())
        editor = GradientEditor(app)
        editor.phase = 'preview'
        editor.live = True
        preview = editor.preview = Mock()
        editor.base, editor.draft = {}, {'edited': True}
        editor.require_focus = Mock()
        editor.send = AsyncMock()
        editor.request = AsyncMock()
        editor.read_view = AsyncMock(return_value={'matrix':[1,0,0,1,4,6]})
        editor.overlay_tool = 'moveTool'

        async def rollback():
            editor.preview = None
            editor.phase = 'editing'

        editor.task = asyncio.create_task(rollback())
        with patch('backend.gradient_editor.require_available'):
            await editor.request_view({'serial':1,'refresh':True,'tracking':True})
            preview.cancel.assert_called_once_with()
            editor.request.assert_not_awaited()
            editor.read_view.assert_not_awaited()
            self.assertEqual(editor.send.await_args.args[0],{'type':'gradient.view','serial':1,'tracking':True})
            await editor.request_view({'serial':2,'refresh':True,'tracking':False})
        editor.request.assert_awaited_once_with('gradient.update',{'draft':editor.draft},view_generation=editor.view_generation)
        editor.read_view.assert_awaited_once_with('moveTool')

    async def test_redraw_navigation_waits_for_cancel_and_never_restarts_an_unknown_preview(self):
        editor = GradientEditor(SimpleNamespace(operation_lock=asyncio.Lock()))
        editor.phase = 'preview'
        editor.live = True
        editor.overlay_tool = 'typeCreateOrEditTool'
        editor.base, editor.draft = {}, {'edited': True}
        editor.require_focus = Mock()
        editor.read_view = AsyncMock()
        editor.send = AsyncMock()
        editor.request = AsyncMock()
        cancelled = asyncio.Event()
        preview = editor.preview = Mock(native_view=False, view_ready=False)
        preview.cancel.side_effect = cancelled.set
        editor.task = asyncio.get_running_loop().create_future()
        event = {'serial': 1, 'refresh': True, 'tracking': True}
        navigation = asyncio.create_task(editor.request_view(event))
        await asyncio.wait_for(cancelled.wait(), 1)
        self.assertFalse(navigation.done())
        editor.read_view.assert_not_awaited()
        editor.send.assert_not_awaited()
        editor.phase = 'error'
        editor.task.set_result(None)
        await navigation
        preview.cancel.assert_called_once_with()
        editor.read_view.assert_not_awaited()
        editor.request.assert_not_awaited()
        self.assertIsNone(editor.send.await_args.args[0]['view'])
        self.assertFalse(editor.resume_preview_after_view)

    async def test_navigation_hover_refresh_stays_on_idle_canvas_and_stops_on_change(self):
        from itertools import product
        cases = [('idle', 2), ('edge', 0), ('foreign', 0), ('button', 0), ('wrong_key', 0),
                 ('release', 1), ('moving', 1), ('new_target', 1), ('closed', 1)]
        for tool, (case, expected) in product(('zoomTool', 'rotateTool'), cases):
            with self.subTest(case=case, tool=tool):
                gui = Mock()
                gui.GetClassName.side_effect = {2:'PSViewC', 3:'Static'}.__getitem__
                gui.GetParent.return_value = 2
                gui.WindowFromPoint.side_effect = lambda pt: 4 if case=='edge' and pt[0]<100 else 3
                gui.ScreenToClient.side_effect = lambda h, pt: (pt[0]-20, pt[1]-10)
                editor = GradientEditor(SimpleNamespace(desktop=SimpleNamespace(gui=gui)))
                editor.hwnd, editor.owner, editor.phase, editor.target = 9, 1, 'editing', {}
                other = 'rotateTool' if tool=='zoomTool' else 'zoomTool'
                editor.held_navigation = Mock(return_value=other if case=='wrong_key' else tool)
                api = Mock()
                api.GetAsyncKeyState.side_effect = lambda key: 0x8000 if case=='button' and key==1 else 0
                api.GetCursorPos.return_value = (100, 50)
                process = SimpleNamespace(GetWindowThreadProcessId=lambda h:(4, 8 if h==2 and case=='foreign' else 7))
                user = SimpleNamespace(GetPropW=lambda h, name:3)
                async def change(_):
                    if case=='release': editor.held_navigation.return_value = None
                    if case=='moving': api.GetCursorPos.return_value = (105, 51)
                    if case=='new_target': editor.target = {}
                    if case=='closed': editor.cancel_requested = True
                with patch.dict(sys.modules, win32process=process, win32api=api, win32con=SimpleNamespace(WM_MOUSEMOVE=512)), \
                        patch('ctypes.windll',SimpleNamespace(user32=user),create=True), patch('asyncio.sleep', change):
                    await editor.refresh_navigation_hover(editor.view_generation, editor.target, tool)
                self.assertEqual([call.args for call in gui.PostMessage.call_args_list],
                                 [(2,512,0,(40<<16)|x) for x in [79,80][:expected]])
                api.SetCursorPos.assert_not_called()

    async def test_navigation_requires_same_held_key_after_verified_rollback(self):
        from itertools import product
        cases = [('zoomTool','zoomTool',False), ('rotateTool','rotateTool',False),
                 ('zoomTool',None,False), ('zoomTool','rotateTool',False),
                 ('zoomTool','zoomTool',True), (None,None,False)]
        for legacy, (held, after, changed) in product((True, False), cases):
            app=SimpleNamespace(operation_lock=asyncio.Lock())
            editor=GradientEditor(app)
            editor.phase,editor.overlay_tool,editor.legacy_preview='preview','typeCreateOrEditTool',legacy
            editor.require_focus=Mock()
            editor.held_navigation=Mock(side_effect=[held,after])
            editor.send=AsyncMock()
            editor.read_view=AsyncMock(return_value={'tool':held})
            editor.refresh_navigation_hover=AsyncMock()
            preview=editor.preview=Mock()
            async def rollback():
                editor.phase,editor.preview='editing',None
                if changed:
                    editor.view_generation+=1
            editor.task=asyncio.create_task(rollback())
            with patch('backend.gradient_editor.require_available'), \
                    patch.object(asyncio.get_running_loop(), 'run_in_executor') as warm:
                await editor.request_view({'serial':1,'refresh':True,'tracking':True})
            if held:
                from backend.com_worker import prewarm
                warm.assert_called_once_with(None, prewarm, 'view')
            else:
                warm.assert_not_called()
            preview.cancel.assert_called_once_with()
            if not legacy and held and held==after and not changed:
                editor.refresh_navigation_hover.assert_awaited_once_with(editor.view_generation, editor.target, held)
            else:
                editor.refresh_navigation_hover.assert_not_awaited()
            if held and held==after and not changed:
                editor.read_view.assert_awaited_once_with(navigation=(held,editor.view_generation))
            else:
                editor.read_view.assert_not_awaited()

    async def test_native_rotation_only_after_confirmed_exit_and_matching_hold(self):
        for reason in ('ready','released','unknown','stale','wrong-tool'):
            editor=GradientEditor(SimpleNamespace(operation_lock=asyncio.Lock()))
            editor.phase,editor.overlay_tool,editor.legacy_preview='preview','moveTool',True
            editor.require_focus=Mock()
            editor.held_navigation=Mock(side_effect=['rotateTool',None if reason=='released' else 'rotateTool','rotateTool'])
            editor.send=AsyncMock()
            editor.read_view=AsyncMock()
            preview=editor.preview=Mock(pause_rotation=True,view_ready=True)
            async def rollback():
                preview.cancel.assert_called_once_with(rotation_exit={'gesture':17,'tool':'moveTool'})
                preview.rotation_ready=0 if reason=='wrong-tool' else 17
                editor.read_view.assert_not_called()
                editor.phase,editor.preview=('error' if reason=='unknown' else 'editing'),None
                if reason=='stale':
                    editor.view_generation+=1
            editor.task=asyncio.create_task(rollback())
            with patch('backend.gradient_editor.require_available'):
                await editor.request_view(dict(serial=1,refresh=True,tracking=True,rotate_gesture=17))
            editor.read_view.assert_not_awaited()
            if reason=='stale':
                editor.send.assert_not_called()
            else:
                self.assertEqual(editor.send.await_args.args[0].get('native_rotate_ready'),17 if reason=='ready' else None)
            self.assertFalse(editor.resume_preview_after_view)

    async def test_rotated_draft_stays_native_until_edit_or_explicit_apply(self):
        for action in ('gradient.update','gradient.apply','gradient.cancel'):
            with self.subTest(action=action), tempfile.TemporaryDirectory() as root, patch('backend.gradient_editor.require_available'):
                editor,_=self.css_editor(root)
                editor.overlay_tool='moveTool'
                editor.owns_overlay=Mock(return_value=True)
                editor.draft['fill']['options']['angle']=75
                editor.phase='preview'
                previous=editor.preview=Mock(pause_rotation=True,view_ready=True,rotation_ready=17)
                editor.held_navigation=Mock(return_value='rotateTool')
                editor.native_view_available=AsyncMock(return_value=True)
                editor.read_view=AsyncMock(return_value={'tool':'moveTool','matrix':[0,-1,1,0,0,0]})
                editor.refresh_restored_revision=AsyncMock()
                async def rollback():
                    previous.cancel.assert_called_once_with(rotation_exit={'gesture':17,'tool':'moveTool'})
                    editor.finish_cancelled(restored=True)
                    editor.preview=None
                editor.task=asyncio.create_task(rollback())
                await editor.request_view(dict(serial=1,refresh=True,tracking=True,rotate_gesture=17))
                await editor.request_view(dict(serial=2,refresh=True))
                bound=await editor.suspend_for_frame(editor.owner)
                self.assertEqual(bound,editor.target)
                self.assertIsNot(bound['layer_ids'],editor.target['layer_ids'])
                await editor.request_view(dict(serial=3,refresh=True))
                await editor.request_view(dict(serial=4,refresh=True,tracking=True))
                await editor.request_view(dict(serial=5,refresh=True))
                await editor.request('gradient.update',{'draft':deepcopy(editor.draft),'pointerReleased':True})
                editor.run_live.assert_not_called()
                self.assertIsNone(editor.preview)
                self.assertTrue(editor.refresh_revision)
                self.assertFalse(editor.app.operation_lock.locked())
                editor.refresh_restored_revision.assert_not_awaited()
                value=deepcopy(editor.draft)
                if action=='gradient.update':
                    value['fill']['options']['angle']=20
                await editor.request(action,{'draft':value,'pointerReleased':True})
                if action=='gradient.cancel':
                    editor.run_live.assert_not_called()
                    self.assertEqual(editor.phase,'closed')
                else:
                    await editor.task
                    editor.refresh_restored_revision.assert_awaited_once()
                    editor.run_live.assert_awaited_once_with(editor.preview)
                    self.assertEqual(editor.preview.phase,'preview' if action=='gradient.update' else 'commit')
                    self.assertEqual(editor.preview.paint,value)

    async def test_preview_feedback_requires_the_latest_verified_host_frame(self):
        editor=GradientEditor(None);editor.phase='preview';editor.send_state=AsyncMock()
        preview=editor.preview=SimpleNamespace(phase='preview',seq=4)
        await editor.preview_progress(preview,{'stage':'ready','frame':3})
        self.assertEqual(editor.message,'正在更新 PS 画布…')
        await editor.preview_progress(preview,{'stage':'ready','frame':4})
        self.assertEqual(editor.message,'已更新 PS 画布')
        preview.phase='cancel';editor.message='保留取消状态'
        await editor.preview_progress(preview,{'stage':'ready','frame':5})
        self.assertEqual(editor.message,'保留取消状态')
        self.assertEqual(editor.send_state.await_count,2)

    async def test_navigation_does_not_redisplay_pending_paint_but_new_edit_does(self):
        editor=GradientEditor(None);editor.phase='preview';editor.send_state=AsyncMock()
        preview=editor.preview=SimpleNamespace(phase='preview',native_view=True,seq=4,paint_seq=4,frame_ack=4)
        await editor.preview_progress(preview,{'stage':'ready','frame':4})
        for seq in (5,6,7):
            preview.seq=seq
            await editor.preview_progress(preview,{'stage':'latest','frame':4})
        editor.send_state.assert_awaited_once()
        preview.paint_seq=preview.seq=8
        await editor.preview_progress(preview,{'stage':'latest','frame':4})
        self.assertEqual(editor.message,'正在更新 PS 画布…')
        self.assertEqual(editor.send_state.await_count,2)

    async def test_owned_dropdown_keeps_preview_scope_and_foreign_windows_are_rejected(self):
        gui=SimpleNamespace(GetClassName=Mock(return_value='ImGui Platform'),GetAncestor=Mock(return_value=11))
        editor=GradientEditor(SimpleNamespace(desktop=SimpleNamespace(gui=gui)))
        editor.hwnd=11;editor.process=SimpleNamespace(pid=22)
        process=SimpleNamespace(GetWindowThreadProcessId=Mock(return_value=(33,22)))
        with patch.dict(sys.modules,win32process=process):
            self.assertTrue(editor.owns_foreground(44))
            gui.GetAncestor.return_value=99
            self.assertFalse(editor.owns_foreground(44))
            gui.GetAncestor.return_value=11;process.GetWindowThreadProcessId.return_value=(33,99)
            self.assertFalse(editor.owns_foreground(44))

    async def test_returning_to_photoshop_rechecks_view_without_replaying_saved_preview(self):
        editor=GradientEditor(SimpleNamespace(operation_lock=asyncio.Lock()))
        editor.phase='editing';editor.live=True;editor.base={};editor.draft={'edited':True}
        editor.refresh_revision=True
        editor.require_focus=Mock();editor.send=AsyncMock();editor.read_view=AsyncMock(return_value={'tool':'moveTool'})
        editor.overlay_tool='moveTool';editor.request=AsyncMock()
        with patch('backend.gradient_editor.require_available'):
            await editor.request_view({'serial':1,'refresh':True,'focus_return':True})
        editor.read_view.assert_awaited_once_with(focus_return=True)
        editor.request.assert_not_awaited()

    async def test_opening_saved_draft_previews_after_view_verification(self):
        editor = GradientEditor(SimpleNamespace(operation_lock=asyncio.Lock()))
        editor.phase = 'editing'
        editor.live = True
        editor.base, editor.draft = {}, {'edited': True}
        editor.require_focus = Mock()
        editor.send = AsyncMock()
        editor.request = AsyncMock()
        editor.read_view = AsyncMock(return_value={'tool':'moveTool'})
        with patch('backend.gradient_editor.require_available'):
            await editor.request_view({'serial':1, 'refresh':False, 'entering':True})
            await editor.request_view({'serial':2, 'refresh':True})
            await editor.request_view({'serial':3, 'refresh':True, 'focus_return':True})
            await editor.request_view({'serial':4, 'refresh':True, 'entering':True})
        editor.request.assert_awaited_once_with('gradient.update',{'draft':editor.draft},view_generation=editor.view_generation)

    async def test_reopening_legacy_saved_draft_leaves_first_navigation_key_available(self):
        editor = GradientEditor(SimpleNamespace(operation_lock=asyncio.Lock()))
        editor.phase = 'editing'
        editor.live = editor.legacy_preview = True
        editor.base, editor.draft = {}, {'edited': True}
        editor.require_focus = Mock()
        editor.send, editor.request = AsyncMock(), AsyncMock()
        view = {'tool':'moveTool'}
        editor.read_view = AsyncMock(return_value=view)
        with patch('backend.gradient_editor.require_available'):
            await editor.request_view({'serial':1,'refresh':False,'entering':True})
            await editor.request_view({'serial':2,'refresh':True,'focus_return':True})
            await editor.request_view({'serial':3,'refresh':True})
        editor.request.assert_not_awaited()
        self.assertEqual(editor.draft,{'edited':True})
        self.assertTrue(all(call.args[0]['view']==view for call in editor.send.await_args_list))

    def css_editor(self, root, *, legacy=True):
        bridge = SimpleNamespace(busy=False, execute_shape=AsyncMock(
            return_value={'result':json.dumps({'verified':True})}))
        app = SimpleNamespace(bridge=bridge, operation_lock=asyncio.Lock(), broadcast=AsyncMock(),
                              desktop=SimpleNamespace(menu_epoch=4))
        editor = GradientEditor(app)
        editor.phase, editor.live, editor.legacy_preview = 'editing', True, legacy
        editor.base, editor.draft = deepcopy(BASE), deepcopy(BASE)
        editor.target = {'session':'s','document_id':7,'active_layer_id':9,'layer_ids':[9]}
        editor.path = Path(root) / 'draft.json'
        editor.view, editor.vector = {'document':[600,400]}, False
        editor.panel_hint = None
        editor.in_scope = Mock(return_value=True)
        editor.require_focus, editor.require_target = Mock(), Mock()
        editor.run_live, editor.send = AsyncMock(), AsyncMock()
        window=self.bind_window(editor, Mock())
        app.desktop.gui=SimpleNamespace(GetForegroundWindow=Mock(return_value=editor.owner))
        return editor, window

    async def paste_css(self, editor, window):
        await editor.dispatch_window_event(window, {'type':'gradient.css.paste', 'channel':'fill',
            'generation':5, 'text':'linear-gradient(67deg, red, blue)', 'draft':editor.draft}, None)
        return editor.send.await_args.args[0]

    async def test_legacy_css_cancel_preserves_draft_and_never_enters_host_transaction(self):
        for update_first in (False, True):
            with self.subTest(update_first=update_first), tempfile.TemporaryDirectory() as root:
                editor, window = self.css_editor(root)
                reply = await self.paste_css(editor, window)
                self.assertEqual((reply['generation'], reply['channel']), (5, 'fill'))
                self.assertTrue(editor.live)
                draft = {**BASE, 'fill':reply['paint']}
                self.assertNotEqual(draft, BASE)
                sample = {'draft':draft, 'legacy_css_token':reply['legacy_css_token']}
                with patch('backend.gradient_editor.require_available') as available:
                    if update_first:
                        await editor.request('gradient.update', sample)
                        await editor.compare_original(True)
                    await editor.request('gradient.cancel', sample)
                self.assertEqual(editor.phase, 'closed')
                self.assertFalse(editor.live)
                self.assertIsNone(editor.preview)
                self.assertEqual(load_draft(editor.path, BASE, include_css_mode=True), (draft, True))
                self.assertEqual(load_draft(editor.path, BASE), draft)
                self.assertEqual(set(json.loads(editor.path.read_text('utf-8'))), set(BASE))
                available.assert_not_called()
                editor.run_live.assert_not_awaited()
                editor.app.bridge.execute_shape.assert_not_awaited()

    async def test_legacy_css_apply_uses_one_frozen_write_through_existing_local_apply(self):
        with tempfile.TemporaryDirectory() as root:
            editor, window = self.css_editor(root)
            reply = await self.paste_css(editor, window)
            draft = {**BASE, 'fill':reply['paint']}
            sample = {'draft':draft, 'legacy_css_token':reply['legacy_css_token']}
            captured = {}

            async def write(value, *, frozen_target, focus_guard, before_dispatch):
                focus_guard()
                await before_dispatch(frozen_target)
                captured.update(value=value, target=frozen_target)
                return {'result':json.dumps({'verified':True})}

            bridge = editor.app.bridge
            bridge.execute_shape.side_effect = write
            with patch('backend.gradient_editor.require_available'):
                await editor.request('gradient.apply', sample)
                with self.assertRaisesRegex(RuntimeError, '已结束或正在确认'):
                    await editor.request('gradient.apply', sample)
                await editor.task
            bridge.execute_shape.assert_awaited_once()
            editor.require_target.assert_called_once_with(editor.target)
            self.assertEqual(captured, {'value':draft, 'target':editor.target})
            self.assertEqual(editor.phase, 'closed')
            self.assertFalse(editor.path.exists())
            self.assertFalse(editor.app.operation_lock.locked())
            editor.run_live.assert_not_awaited()

    async def test_legacy_css_denies_import_during_an_active_preview_without_disturbing_it(self):
        with tempfile.TemporaryDirectory() as root:
            editor, window = self.css_editor(root)
            editor.phase = 'preview'
            preview = editor.preview = Mock()
            reply = await self.paste_css(editor, window)
            self.assertIn('正在预览', reply['message'])
            self.assertNotIn('paint', reply)
            self.assertIs(editor.preview, preview)
            self.assertEqual(editor.phase, 'preview')
            self.assertTrue(editor.live)
            self.assertEqual(editor.draft, BASE)
            preview.update.assert_not_called()
            preview.cancel.assert_not_called()
            editor.app.bridge.execute_shape.assert_not_awaited()

    async def test_css_without_current_offer_leaves_ordinary_legacy_and_native_preview_routing(self):
        for legacy in (False, True):
            with self.subTest(legacy=legacy), tempfile.TemporaryDirectory() as root:
                editor, window = self.css_editor(root, legacy=legacy)
                reply = await self.paste_css(editor, window)
                self.assertEqual('legacy_css_token' in reply, legacy)
                draft = {**BASE, 'fill':reply['paint']}
                if legacy:
                    with self.assertRaisesRegex(ValueError, '编辑状态已改变'):
                        await editor.request('gradient.update', {'draft':draft, 'legacy_css_token':'stale'})
                    self.assertEqual(editor.draft, BASE)
                    draft['fill']['options']['angle'] = 75
                with patch('backend.gradient_editor.require_available'):
                    await editor.request('gradient.update', {'draft':draft, 'pointerReleased':True})
                await editor.task
                editor.run_live.assert_awaited_once_with(editor.preview)
                self.assertTrue(editor.live)
                self.assertEqual(load_draft(editor.path, BASE, include_css_mode=True), (draft, False))

    async def test_clean_entry_leaves_navigation_in_photoshop_until_first_edit(self):
        with tempfile.TemporaryDirectory() as root, patch('backend.gradient_editor.require_available'):
            editor,window=self.css_editor(root)
            editor.native_view_available=AsyncMock(return_value=True)
            editor.read_view=AsyncMock(return_value=editor.view)
            await editor.request_view({'serial':1,'refresh':False,'entering':True})
            await editor.request_view({'serial':2,'refresh':True,'tracking':True})
            await editor.request_view({'serial':3,'refresh':True})
            self.assertIsNone(editor.preview)
            self.assertFalse(editor.app.operation_lock.locked())
            editor.run_live.assert_not_awaited()
            changed=deepcopy(editor.base)
            changed['fill']['options']['angle']=75
            await editor.request('gradient.update',{'draft':changed})
            await editor.task
            self.assertEqual(editor.preview.paint,changed)
            self.assertFalse(editor.preview.prepared)
            editor.run_live.assert_awaited_once_with(editor.preview)
            await editor.request('gradient.cancel',{})

    async def test_clean_prepare_uses_only_baseline_and_keeps_first_change_in_same_session(self):
        with tempfile.TemporaryDirectory() as root, patch('backend.gradient_editor.require_available'):
            editor,window=self.css_editor(root)
            editor.native_view_available=AsyncMock(return_value=True)
            editor.await_preview_scope=Mock(return_value=True)
            changed=deepcopy(editor.base)
            changed['fill']['options']['angle']=75
            editor.read_view=AsyncMock(return_value=editor.view)
            await editor.request_view({'serial':1,'refresh':False,'entering':True})
            await editor.prepare_clean_preview(window)
            preview=editor.preview
            await editor.task
            self.assertTrue(preview.prepared)
            self.assertEqual(preview.paint,editor.base)
            self.assertEqual(editor.draft,editor.base)
            self.assertFalse(editor.draft_dirty)
            await editor.prepare_clean_preview(window)
            await editor.request('gradient.update',{'draft':changed})
            self.assertIs(editor.preview,preview)
            self.assertEqual(preview.seq,2)
            self.assertEqual(preview.paint,changed)
            await editor.request('gradient.cancel',{})
            self.assertEqual(preview.phase,'cancel')
            editor.run_live.assert_awaited_once_with(preview)

    async def test_css_paste_releases_only_a_clean_preparation(self):
        with tempfile.TemporaryDirectory() as root, patch('backend.gradient_editor.require_available'):
            editor,window=self.css_editor(root)
            editor.native_view_available=AsyncMock(return_value=True)
            async def finish(preview):
                self.assertEqual(preview.phase,'cancel')
                editor.finish_cancelled(restored=True)
                editor.preview=None
                editor.app.operation_lock.release()
            editor.run_live=finish
            await editor.prepare_clean_preview(window)
            reply=await self.paste_css(editor,window)
            self.assertIn('legacy_css_token',reply)
            self.assertEqual(editor.phase,'editing')
            self.assertFalse(editor.app.operation_lock.locked())

    async def test_untouched_preparation_closes_without_a_write_on_apply(self):
        with tempfile.TemporaryDirectory() as root, patch('backend.gradient_editor.require_available'):
            editor,window=self.css_editor(root)
            editor.native_view_available=AsyncMock(return_value=True)
            await editor.prepare_clean_preview(window)
            await editor.task
            await editor.request('gradient.apply',{'draft':editor.base})
            self.assertEqual(editor.phase,'closing')
            self.assertEqual(editor.preview.phase,'cancel')

    async def test_clean_prepare_rejects_old_view_focus_draft_slots_and_legacy_com(self):
        with tempfile.TemporaryDirectory() as root:
            for case in ('old','focus','draft','slots','unsupported','cancel','generation','css','field'):
                editor,window=self.css_editor(root)
                async def available(_, *, preparing):
                    self.assertTrue(preparing)
                    if case=='old':editor.window=None
                    if case=='focus':editor.in_scope.return_value=False
                    if case=='generation':editor.view_generation+=1
                    if case=='field':editor.app.desktop.gui.GetForegroundWindow.return_value=editor.hwnd
                    return case!='unsupported'
                editor.native_view_available=available
                editor.await_preview_scope=Mock(side_effect=editor.in_scope)
                if case=='draft':editor.draft['fill']['options']['angle']=75
                if case=='slots':editor.effect_slots=[{},{}]
                if case=='cancel':editor.cancel_requested=True
                if case=='css':editor.legacy_css_draft=True
                with patch('backend.gradient_editor.require_available') as check:
                    await editor.prepare_clean_preview(window)
                    check.assert_not_called()
                self.assertIsNone(editor.preview,case)
                editor.run_live.assert_not_awaited()

    async def test_legacy_duplicate_draft_update_does_not_start_modal_preview(self):
        editor=GradientEditor(SimpleNamespace(operation_lock=asyncio.Lock()))
        editor.phase='editing';editor.live=editor.legacy_preview=True
        editor.base=deepcopy(BASE);editor.draft=deepcopy(BASE)
        editor.draft['fill']['options']['angle']=75
        editor.in_scope=Mock(return_value=True);editor.require_focus=Mock()
        with patch('backend.gradient_editor.require_available') as available:
            await editor.request('gradient.update', {'draft':editor.draft})
        available.assert_not_called()
        self.assertIsNone(editor.preview)
        self.assertIsNone(editor.draft_timer)
        self.assertFalse(editor.draft_dirty)

    async def test_mode_switch_keeps_live_preview_and_uses_same_view(self):
        editor=GradientEditor(None)
        editor.phase='preview'
        editor.preview=Mock()
        editor.view={'matrix':[1,0,0,1,0,0]}
        editor.require_focus=Mock()
        editor.send=AsyncMock()
        editor.read_view=AsyncMock()
        await editor.request_view({'serial':1,'refresh':False})
        editor.preview.cancel.assert_not_called()
        editor.read_view.assert_not_awaited()
        editor.send.assert_awaited_once_with({'type':'gradient.view','serial':1,'view':editor.view,'message':''})

    async def test_shape_switch_opens_a_draft_without_committing_the_type(self):
        for channel in ('fill','stroke'):
            with self.subTest(channel=channel), tempfile.TemporaryDirectory() as root:
                source=deepcopy(BASE)
                source['fill']={'kind':'solid','enabled':True,'rgb':[12,34,56]}
                seed=deepcopy(source)
                seed[channel]=deepcopy(BASE['fill'])
                if channel=='stroke':seed[channel]['width']=1
                target={'session':'s','document_id':5,'layer_ids':[4],'active_layer_id':4}
                shape={**source,'available':True,'baseline':'solid','vector':True,'gradient_editor':True}
                desktop=SimpleNamespace(visible=True,menu_epoch=9,target=77,color_editor_active=True,
                    menu_layer_context={**target,'shape_editor':shape},panel_context=SimpleNamespace(current={}),
                    preview_input_guard=None,require_action_focus=Mock(),hide_if_epoch=Mock())
                inspect=Mock(return_value={'gradient_target':target,'shape_editor':shape})
                app=SimpleNamespace(desktop=desktop,operation_lock=asyncio.Lock(),runtime=root,
                    bridge=SimpleNamespace(transport=SimpleNamespace(call=inspect),_status_snapshot=lambda:{}),
                    dispatch=AsyncMock())
                editor=GradientEditor(app)
                editor.prepare_window=AsyncMock(return_value=(SimpleNamespace(stdin=Mock()),99))
                editor.show_loading=AsyncMock()
                editor.start_window=AsyncMock()
                args={'menu_epoch':9,'params':{'channel':channel,'draft':seed,'preview':False}}
                with patch('backend.gradient_editor.require_available'):
                    await editor.open(args)
                app.dispatch.assert_not_awaited()
                editor.start_window.assert_awaited_once()
                self.assertEqual(editor.transition_origin,source)
                self.assertEqual(editor.draft,seed)
                self.assertNotEqual(editor.path,draft_path(root,target,shape))

    async def test_caps_adjustment_opens_only_after_verified_confirmation(self):
        for live, verified in ((False,True),(True,True),(True,False)):
            with self.subTest(live=live,verified=verified), tempfile.TemporaryDirectory() as root:
                source=deepcopy(BASE)
                source['stroke']={**deepcopy(source['fill']),'width':2}
                adjusted=deepcopy(source)
                adjusted['stroke']['stops'][0]['rgb']=[190,25,65]
                target={'session':'s','document_id':5,'layer_ids':[4],'active_layer_id':4}
                shape={**adjusted,'available':True,'baseline':'confirmed','revision':'confirmed:2'}
                warming = threading.Event()
                window = SimpleNamespace(stdin=Mock())
                def read_target(*_, **__):
                    self.assertTrue(warming.wait(2), 'Native window did not warm alongside target inspection')
                    return {'gradient_target':target,'shape_editor':shape}
                inspect=Mock(side_effect=read_target)
                desktop=SimpleNamespace(visible=True,menu_epoch=9,target=77,color_editor_active=True,
                    menu_layer_context={**target,'shape_editor':source},panel_context=SimpleNamespace(current={}),
                    preview_input_guard=None,require_action_focus=Mock(),hide_if_epoch=Mock())
                app=SimpleNamespace(desktop=desktop,operation_lock=asyncio.Lock(),runtime=root,
                    bridge=SimpleNamespace(transport=SimpleNamespace(call=inspect),_status_snapshot=lambda:{}),
                    dispatch=AsyncMock(return_value={'result':json.dumps({'verified':True})}))
                editor=GradientEditor(app)
                async def prepare_window(_, owner):
                    self.assertEqual(owner,77)
                    warming.set()
                    return window, 99
                editor.prepare_window=AsyncMock(side_effect=prepare_window)
                editor.show_loading=AsyncMock()
                editor.start_window=AsyncMock()
                released=asyncio.Event()
                committed=asyncio.Event()
                async def terminal():
                    await released.wait()
                    return verified
                async def commit(*_):committed.set()
                if live:
                    app._mask_preview=SimpleNamespace(epoch=9)
                    app._mask_preview_task=asyncio.create_task(terminal())
                args={'menu_epoch':9,'params':{'channel':'stroke','draft':adjusted,'preview':live}}
                with (patch('backend.gradient_editor.require_available'),
                      patch('backend.gradient_editor.dispatch_preview',side_effect=commit) as preview):
                    task=asyncio.create_task(editor.open(args))
                    if live:
                        await asyncio.wait_for(committed.wait(),2)
                        inspect.assert_not_called()
                        editor.prepare_window.assert_not_called()
                        editor.start_window.assert_not_called()
                        released.set()
                        preview.assert_awaited_once_with(app,'mask.preview.commit',{
                            'menu_epoch':9,'params':adjusted,'return_to_menu':True})
                        app.dispatch.assert_not_called()
                    if not verified:
                        with self.assertRaisesRegex(RuntimeError,'结果未确认'):await task
                        inspect.assert_not_called()
                        editor.start_window.assert_not_called()
                        continue
                    await task
                if not live:
                    app.dispatch.assert_awaited_once_with('action.execute',{
                        'name':'shape.paint','menu_epoch':9,'params':adjusted,'return_to_menu':True})
                launcher, epoch, warmup=editor.start_window.await_args.args
                self.assertEqual((launcher, epoch),(desktop,9))
                self.assertEqual(warmup.result(),(window,99))
                window.stdin.close.assert_called_once()
                self.assertEqual((editor.channel,editor.draft['stroke']['stops'][0]['rgb']),('stroke',[190,25,65]))

    def test_offer_paints_accepted_menu_before_the_background_cache_catches_up(self):
        now=int(time.time()*1000)-25
        target=dict(session='test',document_id=3,layer_ids=[4],kind='shape-fill')
        snapshot=dict(target,plugin_time_ms=now,menu_request_id='a'*32,menu_phase='completed',
                      gradient_invitation='split',style_paint=BASE['fill'],
                      shape_editor=dict(BASE,available=True,gradient_editor=True))
        delivery=dict(accepted=True,epoch=7,request_id='a'*32,menu_phase='completed',editor_omitted=False)
        desktop=SimpleNamespace(menu_epoch=7,menu_layer_context=snapshot,menu_context_delivery=delivery,
                                layer_context={},color_editor_active=True)
        editor=GradientEditor(SimpleNamespace(desktop=desktop,bridge=Mock(_status_snapshot=lambda:{})))
        def offer():return editor._offer_event(desktop,7,'fill')
        self.assertEqual(offer().get('paint'),BASE['fill'])
        desktop.layer_context=dict(target,layer_ids=[2],plugin_time_ms=now-100)
        self.assertEqual(offer().get('paint'),BASE['fill'])
        for update in (dict(accepted=False),dict(request_id='b'*32),dict(epoch=6),
                       dict(editor_omitted=True),dict(menu_phase='basic')):
            desktop.menu_context_delivery={**delivery,**update}
            self.assertNotIn('paint',offer())
        desktop.menu_context_delivery=delivery
        for update in (dict(plugin_time_ms=now),dict(plugin_time_ms=now+1),dict(session='other')):
            desktop.layer_context={**target,'layer_ids':[2],'plugin_time_ms':now-100,**update}
            self.assertNotIn('paint',offer())
        desktop.layer_context={}
        for update in (dict(plugin_time_ms=now-3000),dict(locked=True),dict(layer_ids=[4,5]),
                       dict(background=True),dict(menu_phase='basic'),dict(menu_request_id='')):
            desktop.menu_layer_context={**snapshot,**update}
            self.assertNotIn('paint',offer())

    async def test_offer_never_reads_photoshop_or_loads_an_expired_menu(self):
        target={'session':'test','document_id':3,'layer_ids':[4]}
        desktop=SimpleNamespace(visible=True,target=7,menu_epoch=4,color_editor_active=True,
                                settings={'gradient_direct_overlay':True},
                                menu_layer_context={**target,'shape_editor':{**BASE,'available':True}},
                                layer_context={**target,'plugin_time_ms':time.time()*1000})
        bridge=Mock()
        bridge._status_snapshot.return_value={}
        editor=GradientEditor(SimpleNamespace(desktop=desktop,bridge=bridge))
        stream=Mock()
        stream.drain=AsyncMock()
        window=SimpleNamespace(stdin=stream,returncode=None)
        warmup=asyncio.get_running_loop().create_future()
        editor.standby=(7,warmup)
        editor.prewarm=Mock()
        stale=asyncio.create_task(editor.offer(4))
        await asyncio.sleep(0)
        desktop.menu_epoch=5
        warmup.set_result((window,8))
        await stale
        stream.write.assert_not_called()
        await editor.offer(5)
        event=json.loads(stream.write.call_args.args[0])
        self.assertEqual(event['type'],'gradient.offer')
        self.assertEqual(event['paint'],BASE['fill'])
        desktop.layer_context['layer_ids']=[8]
        await editor.offer(5)
        self.assertNotIn('paint',json.loads(stream.write.call_args.args[0]))
        bridge.transport.call.assert_not_called()
        self.assertEqual(editor.phase,'closed')
        self.assertIsNone(editor.preview)

    def test_warm_hint_carries_only_epoch_and_owner_for_eligible_single_layer(self):
        from backend.desktop import Desktop
        hint=Mock()
        desktop=SimpleNamespace(settings={'gradient_direct_overlay':True}, menu_epoch=7,
                                target=11,gradient_window_warmup=hint)
        shape=dict(kind='shape-fill',layer_ids=[2],document_id=3)
        for sample in (shape,dict(shape,kind='pixel',gradient_invitation='style')):
            Desktop._warm_gradient_window(desktop,sample)
            hint.assert_called_once_with(7,11)
            hint.reset_mock()
        for extra in (dict(kind='pixel'),dict(locked=True),dict(background=True),
                      dict(layer_ids=[]),dict(layer_ids=[2,3])):
            Desktop._warm_gradient_window(desktop,{**shape,**extra})
        desktop.settings['gradient_direct_overlay']=False
        Desktop._warm_gradient_window(desktop,shape)
        hint.assert_not_called()

    async def test_overlay_reuses_hidden_window_and_disposes_it_when_disabled(self):
        editor = GradientEditor(None)
        pending = SimpleNamespace(stdin=Mock(), returncode=None)
        replacement = SimpleNamespace(stdin=Mock(), returncode=None)
        desktop = SimpleNamespace(settings={'gradient_direct_overlay':True}, hwnd=3, visible=True,
                                  gui=SimpleNamespace(GetForegroundWindow=lambda:11), _workspace_root=lambda hwnd:hwnd)
        editor.window_key = lambda desktop, owner:(owner, desktop.hwnd)
        editor.prepare_window = AsyncMock(side_effect=[(pending, 21), (replacement, 22)])
        editor.prewarm(desktop)
        self.assertIsNone(editor.standby)
        editor.prewarm(desktop, 11)
        standby = editor.standby[1]
        await standby
        desktop.visible = False
        editor.prewarm(desktop)
        self.assertIs(editor.standby[1], standby)
        editor.owner = 11
        async with editor.warming_window(desktop,editor.owner) as warmup:
            self.assertIs(warmup, standby)
        pending.stdin.close.assert_called_once_with()
        editor.prewarm(desktop)
        standby = editor.standby[1]
        desktop.settings['gradient_direct_overlay'] = False
        editor.prewarm(desktop)
        await standby
        await asyncio.sleep(0)
        replacement.stdin.close.assert_called_once_with()

    async def test_retire_idle_standby_closes_only_after_idle_timeout(self):
        editor = GradientEditor(None)
        pending = SimpleNamespace(stdin=Mock(), returncode=None)
        desktop = SimpleNamespace(settings={'gradient_direct_overlay':True}, hwnd=3, visible=False,
                                  gui=SimpleNamespace(GetForegroundWindow=lambda:11), _workspace_root=lambda hwnd:hwnd)
        editor.window_key = lambda desktop, owner:(owner, desktop.hwnd)
        editor.prepare_window = AsyncMock(return_value=(pending, 21))
        editor.prewarm(desktop, 11)
        await editor.standby[1]
        self.assertFalse(editor.retire_idle_standby(60.0))
        self.assertIsNotNone(editor.standby)
        pending.stdin.close.assert_not_called()
        self.assertTrue(editor.retire_idle_standby(0.0))
        self.assertIsNone(editor.standby)
        await asyncio.sleep(0)
        pending.stdin.close.assert_called_once_with()

    async def test_verified_lease_expiry_keeps_draft_and_allows_only_explicit_apply(self):
        for phase in ('preview','applying','closing'):
            with self.subTest(phase=phase):
                editor = GradientEditor(None)
                editor.hwnd, editor.phase, editor.live = 1, phase, True
                editor.cancel_requested = phase == 'closing'
                editor.preview = Mock()
                editor.send = AsyncMock()
                editor.draft = deepcopy(BASE)
                editor.draft['fill']['angle'] = 73.82
                original = deepcopy(editor.draft)
                result = dict(verified=True,cancelled=True,preview=dict(reason='lease-expired'))
                with self.assertRaisesRegex(RuntimeError,'恢复待核对'):
                    await editor.finished({'result':json.dumps(result)})
                self.assertEqual(editor.phase,phase)
                self.assertFalse(editor.retry_apply)
                await editor.finished({'result':json.dumps(dict(result,rollback_verified=True))})
                self.assertEqual(editor.draft,original)
                if phase == 'closing':
                    self.assertEqual(editor.phase,'closed')
                    self.assertFalse(editor.retry_apply)
                    continue
                self.assertEqual(editor.phase,'editing')
                self.assertTrue(editor.refresh_revision)
                self.assertFalse(editor.live)
                self.assertIn('未应用',editor.message)
                await editor.send_state()
                self.assertNotIn('retry_apply',editor.send.call_args.args[0])
                editor.preview = None
                await editor.send_state()
                self.assertEqual(editor.send.call_args.args[0].get('retry_apply',False),phase=='applying')
                await editor.send_state()
                self.assertNotIn('retry_apply',editor.send.call_args.args[0])

    async def test_focus_loss_keeps_window_after_verified_rollback(self):
        editor=GradientEditor(None)
        editor.hwnd=1
        editor.phase='preview'
        result={'result':json.dumps({'verified':True,'cancelled':True,'rollback_verified':True})}
        await editor.finished(result)
        self.assertEqual(editor.phase,'editing')
        editor.phase='closing'
        await editor.finished(result)
        self.assertEqual(editor.phase,'closed')

    async def test_preview_cancelled_before_dispatch_keeps_editor_and_draft(self):
        from backend.mask_preview import MaskPreview, run_preview
        editor = GradientEditor(None)
        preview = editor.preview = MaskPreview(7, deepcopy(BASE))
        editor.hwnd, editor.phase = 1, 'preview'
        editor.require_focus = Mock()
        editor.in_scope = Mock(return_value=True)
        editor.require_target = Mock()
        desktop = SimpleNamespace(menu_epoch=7, mask_preview=preview, event=Mock())

        async def execute(*_, before_dispatch, **__):
            preview.cancel()
            await before_dispatch({})
            self.fail('Cancelled gradient reached the host write')

        lock = asyncio.Lock()
        await lock.acquire()
        app = SimpleNamespace(bridge=SimpleNamespace(execute_shape=execute, busy=False), desktop=desktop,
                              operation_lock=lock, broadcast=AsyncMock(), _mask_preview=preview)
        await run_preview(app, preview, {}, editor)
        self.assertEqual(editor.phase, 'editing')
        self.assertFalse(editor.refresh_revision)
        self.assertIsNone(editor.preview)
        self.assertFalse(lock.locked())

    async def test_effect_gradient_live_preview_on_redraw_document_host_skips_legacy_view(self):
        with tempfile.TemporaryDirectory() as root, patch('backend.gradient_editor.require_available'):
            editor, _ = self.css_editor(root, legacy=False)
            editor.effect_target = True
            editor.live = True
            editor.legacy_preview = False
            editor.base = {**deepcopy(BASE), 'revision': 'effect-1'}
            editor.draft = deepcopy(editor.base)
            editor.revision = 'effect-1'
            editor.native_view_available = AsyncMock(side_effect=AssertionError('native_view_available is legacy-only'))
            changed = deepcopy(editor.base)
            changed['fill']['options']['angle'] = 72
            await editor.request('gradient.update', {'draft': changed})
            await editor.task
            self.assertTrue(editor.live)
            self.assertFalse(editor.legacy_preview)
            self.assertIsNotNone(editor.preview)
            self.assertEqual(editor.preview.effect_index, 0)
            self.assertFalse(editor.preview.gradient_overlay)
            editor.run_live.assert_awaited_once_with(editor.preview)
            editor.native_view_available.assert_not_called()
