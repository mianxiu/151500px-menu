import asyncio
import json
import unittest
from types import SimpleNamespace

from backend.dimension_tools import (
    DIMENSION_XMP_NS,
    DimensionTools,
    decode_dimension_xmp,
    encode_dimension_xmp,
    validate_dimension_payload,
)


def _sample_source():
    return {
        'version': 1,
        'group_name': '尺寸标注',
        'next_id': 2,
        'rig': {
            'projection': 'perspective',
            'origin': [400.0, 500.0],
            'axis_end': [[600.0, 440.0], [260.0, 420.0], [400.0, 260.0]],
            'corner': [[460.0, 360.0], [600.0, 200.0], [260.0, 180.0]],
            'ref_length': [200.0, 150.0, 180.0],
            'unit': 'mm',
            'decimals': 1,
            'uniform_scale': True,
        },
        'style': {
            'arrow': 'filled',
            'stroke_width': 2.0,
            'font_size': 20.0,
            'arrow_size': 12.0,
            'ext_gap': 8.0,
            'ext_overshoot': 10.0,
            'color': [255, 64, 64],
            'axis_color_coding': True,
            'text_horizontal': False,
            'text_break_line': True,
        },
        'items': [
            {
                'id': 1,
                'axis': 0,
                'ext_axis': 2,
                'p1': [400.0, 500.0],
                'p2': [600.0, 440.0],
                'offset': 48.0,
                'custom_label': '',
            }
        ],
    }


def _sample_rendered():
    return [
        {
            'id': 1,
            'name': 'X 200.0 mm',
            'color': [235, 78, 72],
            'stroke_width': 2.0,
            'font_pt': 20.0,
            'stroke_segments': [
                [[400.0, 492.0], [400.0, 442.0]],
                [[600.0, 432.0], [600.0, 382.0]],
                [[400.0, 452.0], [470.0, 431.0]],
                [[530.0, 413.0], [600.0, 392.0]],
            ],
            'fill_polygons': [
                [[400.0, 452.0], [412.0, 445.0], [410.0, 453.0]],
                [[600.0, 392.0], [588.0, 399.0], [590.0, 391.0]],
            ],
            'text': '200.0 mm',
            'text_pos': [500.0, 422.0],
            'text_angle': -16.7,
            'text_matrix': [0.9578, -0.2873, -0.4210, 0.9071],
        }
    ]


class DimensionToolsTests(unittest.TestCase):
    def test_large_message_only_for_matching_dimension_editor(self):
        from unittest.mock import AsyncMock, Mock
        from backend.main import WSHandler

        async def check():
            socket = object.__new__(WSHandler)
            socket.application = SimpleNamespace(settings={'websocket_max_message_size': 65536},
                                                 dispatch=AsyncMock(return_value={}))
            socket.ws_connection = True
            socket.write_message = AsyncMock()
            socket.close = Mock()
            socket._requests = set()
            args = {'menu_epoch': 20, 'params': {'action': 'dimension.apply', 'request': 1,
                                                 'args': {'data': '测' * 24000}}}
            message = json.dumps({'id': 'test', 'action': 'menu.tools.request', 'args': args}, ensure_ascii=False)
            self.assertEqual(socket.max_message_size, 65536)
            socket.on_message(message)
            socket.close.assert_called_once()
            socket.application.menu_tools = SimpleNamespace(dimension_only=True, epoch=20)
            self.assertEqual(socket.max_message_size, 2 * 1024 * 1024)
            for other in (message.replace('dimension.apply', 'text.apply'),
                          message.replace('menu.tools.request', 'menu.tools.preferences'),
                          message.replace('"menu_epoch": 20', '"menu_epoch": 19')):
                socket.on_message(other)
                await asyncio.gather(*socket._requests)
                socket.application.dispatch.assert_not_called()
            socket.on_message(message)
            await asyncio.gather(*socket._requests)
            socket.application.dispatch.assert_awaited_once_with('menu.tools.request', args)

        asyncio.run(check())

    @unittest.skipUnless(__import__('sys').platform == 'win32', 'Requires Windows font APIs')
    def test_dimension_outline_mode_preserves_source_and_falls_back(self):
        src = _sample_source()
        src['items'] *= 512
        src['compact_labels'] = True
        item = dict(_sample_rendered()[0], text='200.0 mm')
        item.pop('font_ps', None)
        args = dict(source=src, rendered=[item] * 512)
        compact = validate_dimension_payload(args)
        self.assertEqual(decode_dimension_xmp(compact['xmp']), src)
        outlines = compact['outlines']
        self.assertEqual(len(outlines['r0'][1]), 2)
        self.assertGreater(outlines['r '][0], 0)
        self.assertTrue(any(len(pt) == 6 for ring in outlines['r0'][1] for pt in ring))
        for change in (dict(font_ps='OtherFace'), dict(text='עברית'), dict(text='1234' * 9)):
            args['rendered'][-1] = dict(item, **change)
            self.assertNotIn('outlines', validate_dimension_payload(args))
        args['rendered'][-1] = item
        src['compact_labels'] = False
        self.assertNotIn('outlines', validate_dimension_payload(args))
        src['compact_labels'] = True
        src['items'] = src['items'][:128]
        args['rendered'] = args['rendered'][:128]
        self.assertNotIn('outlines', validate_dimension_payload(args))

    def test_large_group_round_trip_and_limits(self):
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from backend.dimension_tools import save_dimension_draft, list_document_drafts

        source = _sample_source()
        item, shape = source['items'][0], _sample_rendered()[0]
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / 'drafts.json'
            for count in (1, 32, 33, 64, 65, 128, 129, 256, 511, 512):
                with self.subTest(count=count):
                    source['items'] = [dict(item, id=i, custom_label=f'第{i}条') for i in range(1, count + 1)]
                    rendered = [dict(shape, id=i, text=f'第{i}条') for i in range(1, count + 1)]
                    checked = validate_dimension_payload(dict(source=source, rendered=rendered))
                    self.assertEqual(decode_dimension_xmp(checked['xmp']), source)
                    self.assertEqual(len(checked['rendered']), count)
                    save_dimension_draft(path, 'doc', 'new', source)
                    self.assertEqual(list_document_drafts(path, 'doc')['new']['source'], source)
            with self.assertRaisesRegex(ValueError, '条数不一致'):
                validate_dimension_payload(dict(source=source, rendered=rendered[:-1]))
            source['items'].append(dict(item, id=513))
            with self.assertRaisesRegex(ValueError, '512'):
                validate_dimension_payload(dict(source=source, rendered=rendered + [dict(shape, id=513)]))
            with self.assertRaisesRegex(ValueError, '512'):
                save_dimension_draft(path, 'doc', 'new', source)
            self.assertEqual(len(list_document_drafts(path, 'doc')['new']['source']['items']), 512)

    def test_xmp_round_trip_attribute_and_element(self):
        src = _sample_source()
        xmp = encode_dimension_xmp(src)
        self.assertIn(DIMENSION_XMP_NS, xmp)
        self.assertEqual(decode_dimension_xmp(xmp), src)
        # Adobe XMP may rewrite attributes as child elements
        attr_start = xmp.index('m15100:dimensionSource="') + len('m15100:dimensionSource="')
        attr_end = xmp.index('"', attr_start)
        b64 = xmp[attr_start:attr_end]
        elem_xmp = (
            f'<x:xmpmeta><rdf:RDF><rdf:Description xmlns:m15100="{DIMENSION_XMP_NS}">'
            f'<m15100:dimensionSource>{b64}</m15100:dimensionSource>'
            f'</rdf:Description></rdf:RDF></x:xmpmeta>'
        )
        self.assertEqual(decode_dimension_xmp(elem_xmp), src)
        self.assertIsNone(decode_dimension_xmp('<x:xmpmeta/>'))
        self.assertIsNone(decode_dimension_xmp(f'{DIMENSION_XMP_NS} m15100:dimensionSource="!!invalid!!"'))

    def test_dimension_face_and_separate_arrow_strokes(self):
        def render(**fields):
            return validate_dimension_payload({
                'revision': 's:dim:1', 'group_name': '尺寸标注', 'source': _sample_source(),
                'rendered': [{**_sample_rendered()[0], **fields}],
            })['rendered'][0]
        fields = dict(font_ps='ArialMT', arrow_color=[7, 99, 250],
                      arrow_segments=[[[40, 50], [30, 40]]], text_matrix=[.9, .1, .2, 1.2])
        row = render(**fields)
        for key, value in fields.items():
            self.assertEqual(row[key], value)
        for bad in (dict(font_ps=' '), dict(font_ps='A\nB'), dict(font_ps='a'*201),
                    dict(arrow_color=[256, 0, 0]), dict(arrow_segments=fields['arrow_segments']),
                    dict(arrow_color=[3, 4, 5], arrow_segments=[[[0, 1]]]),
                    dict(text_matrix=[1, 1, 1, 1])):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                render(**bad)

    def test_validate_dimension_payload(self):
        from backend.commands import validate_command
        self.assertIsNotNone(validate_command('dimension.apply'))
        checked = validate_dimension_payload({
            'revision': 's:dim:1',
            'group_name': '  尺寸标注 · 多物体 [20261227-222302-a1b2c3d4e5f6]  ',
            'group_uid': '20261227-222302-a1b2c3d4e5f6',
            'existing_group_id': 42,
            'parent_group_name': ' SIZE ',
            'lock_group': True,
            'source': {**_sample_source(), 'schema': 2, 'group_uid': '20261227-222302-a1b2c3d4e5f6', 'rigs': [_sample_source()['rig']]},
            'rendered': [{
                **_sample_rendered()[0],
                'line_style': 'dashed',
                'text_bold': True,
                'text_color': [255, 255, 255],
                'badge_polygon': [[470.0, 410.0], [530.0, 410.0], [530.0, 434.0], [470.0, 434.0]],
                'badge_fill': [232, 69, 60],
            }],
        })
        self.assertEqual(checked['rendered'][0]['line_style'], 'dashed')
        self.assertTrue(checked['rendered'][0]['text_bold'])
        self.assertEqual(checked['rendered'][0]['badge_fill'], [232, 69, 60])
        self.assertEqual(checked['group_name'], '尺寸标注 · 多物体 [20261227-222302-a1b2c3d4e5f6]')
        self.assertEqual(checked['parent_group_name'], 'SIZE')
        self.assertTrue(checked['lock_group'])
        self.assertEqual(checked['group_uid'], '20261227-222302-a1b2c3d4e5f6')
        self.assertEqual(checked['existing_group_id'], 42)
        self.assertEqual(len(checked['rendered']), 1)
        self.assertIn('m15100:dimensionUid="20261227-222302-a1b2c3d4e5f6"', checked['xmp'])
        self.assertEqual(decode_dimension_xmp(checked['xmp'])['schema'], 2)

        with self.assertRaises(ValueError):
            validate_dimension_payload({'group_name': '尺寸', 'lock_group': 'yes', 'source': _sample_source(), 'rendered': _sample_rendered()})

        with self.assertRaises(ValueError):
            validate_dimension_payload({'group_name': '尺寸', 'group_uid': 'bad uid!!', 'source': _sample_source(), 'rendered': _sample_rendered()})
        with self.assertRaises(ValueError):
            validate_dimension_payload({'group_name': '尺寸', 'source': _sample_source(), 'rendered': []})
        with self.assertRaises(ValueError):
            validate_dimension_payload({'group_name': '尺寸', 'source': _sample_source(), 'rendered': _sample_rendered(), 'unknown': 1})
        bad_color = _sample_rendered()
        bad_color[0]['color'] = [300, 0, 0]
        with self.assertRaises(ValueError):
            validate_dimension_payload({'group_name': '尺寸', 'source': _sample_source(), 'rendered': bad_color})

    def test_dimension_tools_read_and_apply(self):
        src = {**_sample_source(), 'schema': 2, 'group_uid': 'deadbeef1234', 'rigs': [_sample_source()['rig']]}
        xmp = encode_dimension_xmp(src)
        executed = {}

        class FakeTransport:
            def call(self, op, **kwargs):
                self.last = (op, kwargs)
                return {
                    'dimension': {
                        'revision': 'sess1:dim:1',
                        'target': {'session': 'sess1', 'document_id': 7, 'active_layer_id': 11, 'layer_ids': [11]},
                        'document': [1200, 900, 72],
                        'canvas_history': 5,
                        'canvas_reference_available': True,
                        'existing_group_id': 11,
                        'existing_group_name': '尺寸标注 · 透视盒 #01',
                        'existing_group_names': ['尺寸标注 · 透视盒 #01', '背景'],
                        'xmp': xmp,
                    }
                }

        class FakeBridge:
            def __init__(self):
                self.transport = FakeTransport()

            async def execute_dimension(self, target, params, before_dispatch=None):
                executed['target'] = target
                executed['params'] = params
                return {'result': json.dumps({'verified': True, 'group_id': 11, 'locked_parent_id': 12, 'count': len(params['rendered'])})}

        tools = DimensionTools(SimpleNamespace(bridge=FakeBridge()))
        read_res = asyncio.run(tools.read())
        self.assertEqual(read_res['revision'], 'sess1:dim:1')
        self.assertEqual(read_res['existing_group_id'], 11)
        self.assertEqual(read_res['existing_group_name'], '尺寸标注 · 透视盒 #01')
        self.assertEqual(read_res['existing_group_names'], ['尺寸标注 · 透视盒 #01', '背景'])
        self.assertEqual(read_res['source'], src)

        apply_res = asyncio.run(tools.apply({
            'revision': 'sess1:dim:1',
            'group_name': '尺寸标注 · 透视盒 #01',
            'group_uid': 'deadbeef1234',
            'existing_group_id': 11,
            'source': src,
            'rendered': _sample_rendered(),
        }))
        self.assertIn('尺寸标注 · 透视盒 #01', apply_res['message'])
        self.assertIn('已锁定 SIZE 父组', apply_res['message'])
        self.assertEqual(executed['target']['document_id'], 7)
        self.assertEqual(executed['params']['existing_group_id'], 11)
        self.assertEqual(executed['params']['group_uid'], 'deadbeef1234')

        with self.assertRaises(ValueError):
            asyncio.run(tools.apply({'revision': 'wrong', 'source': src, 'rendered': _sample_rendered()}))

    def test_v22_direct_mode_zero_rigs_multi_group_and_local_presets(self):
        import tempfile
        from pathlib import Path

        direct_src = {
            'schema': 2,
            'group_uid': '001122334455',
            'group_name': '尺寸标注 · 直接 #01',
            'active_rig_id': 0,
            'rigs': [],
            'direct_unit': 'mm',
            'direct_decimals': 1,
            'direct_px_per_unit': 2.8346,
            'style': _sample_source()['style'],
            'items': [
                {
                    'id': 1,
                    'rig_id': 0,
                    'axis': 3,
                    'ext_axis': 3,
                    'p1': [100.0, 200.0],
                    'p2': [383.46, 200.0],
                    'offset': -40.0,
                    'custom_label': '',
                }
            ],
        }
        direct_xmp = encode_dimension_xmp(direct_src)
        self.assertEqual(decode_dimension_xmp(direct_xmp), direct_src)

        group2_src = {**_sample_source(), 'schema': 2, 'group_uid': 'aabbccddeeff', 'rigs': [_sample_source()['rig']]}
        group2_xmp = encode_dimension_xmp(group2_src)
        executed = {}

        class FakeTransport:
            def call(self, op, **kwargs):
                return {
                    'dimension': {
                        'revision': 'sess2:dim:1',
                        'target': {'session': 'sess2', 'document_id': 9, 'active_layer_id': 3, 'layer_ids': [3]},
                        'document': [1000, 800, 72],
                        'canvas_history': 12,
                        'canvas_reference_available': True,
                        'existing_group_id': 0,
                        'existing_group_name': '',
                        'existing_group_names': ['尺寸标注 · 直接 #01', '尺寸标注 · 透视盒 #01'],
                        'existing_groups': [
                            {'id': 25, 'name': '尺寸标注 · 直接 #01', 'xmp': direct_xmp},
                            {'id': 31, 'name': '尺寸标注 · 透视盒 #01', 'xmp': group2_xmp},
                        ],
                        'xmp': '',
                    }
                }

        class FakeBridge:
            def __init__(self):
                self.transport = FakeTransport()

            async def execute_dimension(self, target, params, before_dispatch=None):
                executed['params'] = params
                return json.dumps({'verified': True, 'group_id': params.get('existing_group_id', 99), 'count': 1})

        with tempfile.TemporaryDirectory() as tmp:
            app = SimpleNamespace(bridge=FakeBridge(), runtime=Path(tmp))
            tools = DimensionTools(app)

            # Save, list, update, and delete local rig preset on disk
            saved = tools.save_preset({'name': '主产品机位', 'rig': _sample_source()['rig']})
            self.assertEqual(len(saved['saved_rigs']), 1)
            self.assertEqual(saved['saved_rigs'][0]['name'], '主产品机位')
            preset_id = saved['saved_rigs'][0]['id']
            self.assertTrue((Path(tmp) / 'dimension-rigs.json').is_file())

            # Read discovers both existing groups + saved local rig preset even when active layer is normal layer 3
            read_res = asyncio.run(tools.read())
            self.assertEqual(read_res['existing_group_id'], 0)
            self.assertEqual(len(read_res['existing_groups']), 2)
            self.assertEqual(read_res['existing_groups'][0]['id'], 25)
            self.assertEqual(read_res['existing_groups'][0]['source']['rigs'], [])
            self.assertEqual(len(read_res['saved_rigs']), 1)

            # Applying to discovered group #25 succeeds; unknown group #999 is rejected
            apply_res = asyncio.run(tools.apply({
                'revision': 'sess2:dim:1',
                'group_name': '尺寸标注 · 直接 #01',
                'group_uid': '001122334455',
                'existing_group_id': 25,
                'source': direct_src,
                'rendered': _sample_rendered(),
            }))
            self.assertEqual(executed['params']['existing_group_id'], 25)
            with self.assertRaises(ValueError):
                asyncio.run(tools.apply({
                    'revision': 'sess2:dim:1',
                    'group_name': '尺寸标注 · 直接 #01',
                    'existing_group_id': 999,
                    'source': direct_src,
                    'rendered': _sample_rendered(),
                }))

            deleted = tools.delete_preset({'id': preset_id})
            self.assertEqual(deleted['saved_rigs'], [])

    def test_realtime_draft_save_restore_and_clear_on_apply(self):
        import tempfile
        from pathlib import Path

        src = {**_sample_source(), 'schema': 2, 'group_uid': 'feedface1234', 'rigs': [_sample_source()['rig']]}

        class FakeTransport:
            def call(self, op, **kwargs):
                return {
                    'dimension': {
                        'revision': 'sess3:dim:1',
                        'target': {'session': 'sess3', 'document_id': 15, 'active_layer_id': 4, 'layer_ids': [4]},
                        'document': [1280, 900, 96],
                        'document_name': 'ProductBox.psd',
                        'canvas_history': 2,
                        'canvas_reference_available': True,
                        'existing_group_id': 0,
                        'existing_group_name': '',
                        'existing_group_names': [],
                        'existing_groups': [],
                        'xmp': '',
                    }
                }

        class FakeBridge:
            def __init__(self):
                self.transport = FakeTransport()

            async def execute_dimension(self, target, params, before_dispatch=None):
                return json.dumps({'verified': True, 'group_id': 55, 'count': 1})

        with tempfile.TemporaryDirectory() as tmp:
            app = SimpleNamespace(bridge=FakeBridge(), runtime=Path(tmp))
            tools = DimensionTools(app)

            # First read has no drafts
            r1 = asyncio.run(tools.read())
            self.assertEqual(r1['saved_drafts'], {})

            # Real-time auto-save of modified part/rig (never touches PSD!)
            saved = tools.handle_draft({
                'op': 'save',
                'group_key': 'new',
                'source': src,
                'tool_mode': 0,
                'show_rig': True,
            })
            self.assertEqual(saved['op'], 'save')
            self.assertTrue((Path(tmp) / 'dimension-drafts.json').is_file())

            # Reopening Dimension tool on same document automatically returns saved_drafts['new']
            tools2 = DimensionTools(app)
            r2 = asyncio.run(tools2.read())
            self.assertIn('new', r2['saved_drafts'])
            self.assertEqual(r2['saved_drafts']['new']['source']['group_uid'], 'feedface1234')
            self.assertEqual(r2['saved_drafts']['new']['tool_mode'], 0)

            # Applying to Photoshop clears the temporary draft automatically
            asyncio.run(tools2.apply({
                'revision': 'sess3:dim:1',
                'group_name': '尺寸标注 · 透视盒 #01',
                'group_uid': 'feedface1234',
                'source': src,
                'rendered': _sample_rendered(),
            }))
            r3 = asyncio.run(tools2.read())
            self.assertEqual(r3['saved_drafts'], {})


if __name__ == '__main__':
    unittest.main()
