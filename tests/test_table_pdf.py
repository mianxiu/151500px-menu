import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

from pypdf import PdfReader

from backend import table_pdf, text_object


class TablePdfTests(unittest.TestCase):
    def test_asymmetric_spacing_and_text_style_round_trip_as_separate_cells(self):
        style = {'margin_sides': [6, 10, 12, 20], 'padding_sides': [4, 8, 14, 12],
                 'font_family': 'Arial', 'font_size': 20, 'text_color': [255, 0, 128]}
        model = {'schema': 3, 'canvas': {'width': 200, 'height': 80, 'resolution': 72,
                 'mode': 'RGB', 'depth': 8, 'profile': 'sRGB IEC61966-2.1'},
                 'table': [['A', '']], 'align': 'left', 'style': style}
        self.assertEqual(text_object.read(text_object.write('', model)), model)
        glyph = {'bounds': [0, 0, 10, 10], 'path': '0 0 10 10 re f'}
        with tempfile.TemporaryDirectory() as folder, patch.object(table_pdf, '_glyphs', return_value=[glyph]) as shape:
            path = Path(folder) / 'separated.pdf'
            table_pdf.render(model, path)
            shape.assert_called_once_with(['A'], text_family='Arial')
            content = PdfReader(path).pages[0].get_contents().get_data()
            self.assertIn(b'20.5 6.5 69 61 re S', content)
            self.assertIn(b'120.5 6.5 69 61 re S', content)
            self.assertNotIn(b'99.5 0 1 80 re f', content)
            self.assertIn(b'q 1 0 0.501961 rg 0.2 0 0 0.2 32 10 cm /C0 Do Q', content)

    def test_zero_top_padding_and_explicit_vertical_alignment(self):
        model = {'schema': 3, 'canvas': {'width': 100, 'height': 60, 'resolution': 72,
                 'mode': 'RGB', 'depth': 8, 'profile': 'sRGB IEC61966-2.1'},
                 'table': [['A']], 'style': {'padding_sides': [0, 0, 0, 0], 'font_size': 20}}
        glyph = {'bounds': [0, 0, 10, 10], 'path': '0 0 10 10 re f'}
        with tempfile.TemporaryDirectory() as folder, patch.object(table_pdf, '_glyphs', return_value=[glyph]):
            for align, y in (('top', 1), ('center', 29), ('bottom', 57)):
                with self.subTest(align=align):
                    model['style']['vertical_align'] = align
                    self.assertEqual(text_object.read(text_object.write('', model)), model)
                    path = Path(folder) / (align + '.pdf')
                    table_pdf.render(model, path)
                    self.assertIn(f'0.2 0 0 0.2 1 {y} cm /C0 Do Q'.encode(),
                                  PdfReader(path).pages[0].get_contents().get_data())

    def test_spacing_modes_and_oversized_values(self):
        self.assertEqual(text_object.table_style({'padding': 0, 'margin': 0}, 2), {'padding': 0, 'margin': 0})
        for style in ({'padding': 1, 'padding_sides': [0] * 4}, {'margin_sides': [0, 0, 0]},
                      {'margin_sides': [0, 0, -1, 0]}, {'margin': True}, {'font_size': 0}):
            with self.subTest(style=style), self.assertRaises(ValueError):
                text_object.table_style(style, 2)
        margin, padding, _ = table_pdf._cell_insets({'margin': 15000, 'padding_sides': [0, 15000, 5000, 0]},
                                                   100, 40, 1, 1, False)
        self.assertEqual(margin, (16, 40, 16, 40))
        self.assertLess(padding[1] + padding[3], 20)
        self.assertLess(padding[0] + padding[2], 8)

    def test_page_size_layout_progress_and_repeated_cell_outline(self):
        model={'schema':3,'canvas':{'width':401,'height':186,'resolution':300,'mode':'RGB',
               'depth':8,'profile':'sRGB IEC61966-2.1'},'table':[['中文','\u200b\u3000\ufeff'],['中文','中文']],
               'align':'right','style':{'mode':'tags','weights':[1,2],'radius':7,'fill':[21,22,23]}}
        glyph={'bounds':[-2,5,10,15],'path':'-2 5 10 15 re f'}
        with tempfile.TemporaryDirectory() as folder, patch.object(table_pdf,'_glyphs',return_value=[glyph]) as shape:
            path=Path(folder)/'table.pdf'
            stages=[]
            table_pdf.render(model,path,stages.append)
            shape.assert_called_once_with(['中文'])
            self.assertEqual(stages[-2:],['表格已排版 1/2 行','表格已排版 2/2 行'])
            data=path.read_bytes()
            pdf=PdfReader(path)
            self.assertEqual(len(pdf.pages),1)
            page=pdf.pages[0]
            self.assertAlmostEqual(float(page.mediabox.width),96.24)
            self.assertAlmostEqual(float(page.mediabox.height),44.64)
            self.assertEqual(len(page['/Resources']['/XObject']),1)
            self.assertEqual(page.get_contents().get_data().count(b'/C0 Do'),3)
            with self.assertRaises(FileExistsError):
                table_pdf.render(model,path)
            self.assertEqual(path.read_bytes(),data)

    def test_warm_cache_requests_only_missing_cells_and_keeps_font_modes_separate(self):
        shapes=[{'path':'first'},{'path':'second'}]
        with patch.dict(table_pdf._glyph_cache,{},clear=True), patch.object(
                table_pdf,'_request_wpf',side_effect=[[shapes[0]], [shapes[1]], [shapes[0]]]) as native:
            first=table_pdf._glyphs(['𠀀','𠀀'])
            second=table_pdf._glyphs(['𠀀','new'])
            styled=table_pdf._glyphs(['𠀀'],text_family='Microsoft YaHei')
            self.assertEqual(first,[shapes[0],shapes[0]])
            self.assertEqual(second,shapes)
            self.assertEqual(styled,[shapes[0]])
            self.assertEqual([call.args[0] for call in native.call_args_list], [
                {'cells':['𠀀'],'family':None}, {'cells':['new'],'family':None},
                {'cells':['𠀀'],'family':'Microsoft YaHei'}])
    def test_table_trial_keeps_reference_fallback_and_engine_cache_separate(self):
        reference = {'path':'reference'}
        directwrite = {'path':'native'}
        sample = '\u4e2d'
        key = (sample, False)
        with patch.dict(table_pdf._glyph_cache,{},clear=True), patch.object(table_pdf,'_request_outlines',
                side_effect=[None,[directwrite]]) as native, patch.object(table_pdf,'_request_wpf',
                return_value=[reference]) as wpf:
            with patch.dict('os.environ', {'PX_MENU_DIRECTWRITE_TABLE_TRIAL':'0'}):
                self.assertEqual(list(table_pdf._table_outlines([[sample]],None,False)),[(key,reference)])
            native.assert_not_called()
            with patch.dict('os.environ', {'PX_MENU_DIRECTWRITE_TABLE_TRIAL':'1'}):
                with self.assertLogs(table_pdf.log,level='WARNING'):
                    self.assertEqual(list(table_pdf._table_outlines([[sample]],None,False)),[(key,reference)])
                with self.assertLogs(table_pdf.log,level='INFO'):
                    self.assertEqual(list(table_pdf._table_outlines([[sample]],None,False)),[(key,directwrite)])
                    self.assertEqual(list(table_pdf._table_outlines([[sample]],None,False)),[(key,directwrite)])
            self.assertEqual(table_pdf._glyphs([sample]),[reference])
        self.assertEqual(native.call_count,2)
        self.assertEqual(wpf.call_count,1)

    def test_late_trial_failure_falls_back_to_wpf_for_all_batches_and_weights(self):
        body = [f'Cell {i}' for i in range(97)]
        rows = [['Heading'],*[[cell] for cell in body]]
        for missing in ('later regular batch', 'bold heading'):
            with self.subTest(missing=missing):
                def unverified(payload, *, missing_ok):
                    if missing == 'later regular batch' and payload['cells'] == body[-1:]:
                        return None
                    if missing == 'bold heading' and payload.get('bold'):
                        raise ValueError('Invalid bold reply')
                    return [{'path':'directwrite'} for _ in payload['cells']]

                def reference(payload):
                    path = 'wpf-bold' if payload.get('bold') else 'wpf-regular'
                    return [{'path':path} for _ in payload['cells']]

                with patch.dict('os.environ', {'PX_MENU_DIRECTWRITE_TABLE_TRIAL':'1'}), \
                     patch.dict(table_pdf._glyph_cache,{},clear=True), \
                     patch.object(table_pdf,'_request_outlines',side_effect=unverified) as native, \
                     patch.object(table_pdf,'_request_wpf',side_effect=reference) as wpf, \
                     self.assertLogs(table_pdf.log,level='WARNING') as warnings:
                    found = dict(table_pdf._table_outlines(rows,'Exact family',True))
                self.assertEqual(found,{**{(cell,False):{'path':'wpf-regular'} for cell in body},
                                         ('Heading',True):{'path':'wpf-bold'}})
                self.assertEqual([entry.args[0]['cells'] for entry in wpf.call_args_list],
                                 [body[:96],body[96:],['Heading']])
                self.assertEqual(wpf.call_args.args[0],{'family':'Exact family','cells':['Heading'],'bold':True})
                self.assertEqual(native.call_count,2 if missing == 'later regular batch' else 3)
                self.assertEqual(len(warnings.output),1)

    def test_missing_directwrite_executable_never_retries_the_same_binary(self):
        payload = {'family':None,'cells':['body']}
        with patch.object(table_pdf,'_worker_request',side_effect=FileNotFoundError) as worker, \
             patch.object(table_pdf.subprocess,'run') as one_shot:
            with self.assertRaises(FileNotFoundError):
                table_pdf._request_outlines(payload,missing_ok=True)
        worker.assert_called_once_with(payload)
        one_shot.assert_not_called()

    def test_glyph_protocol_checks_metrics_paths_styles_and_missing_face(self):
        path='0 0 m\n1 1 l\n2 4 6 2 8 0 c\nh\nf*\n'
        base={'bounds':[0,0,8,4],'advance':9,'baseline':10}
        table={'cells':['𠀀'],'family':'Microsoft YaHei'}
        text={'directory':'','lines':[{'text':'A','runs':[{}],'kerns':[]}]}
        def read(outline, payload=table):
            return table_pdf._read_glyph_response(json.dumps({'status':0,'outlines':[outline]}),
                                                 payload,missing_ok=True)
        self.assertEqual(read({**base,'path':path})[0]['path'],path)
        self.assertEqual(read({**base,'runs':[{'run':0,'path':path}]},text)[0]['runs'][0]['run'],0)
        with self.assertRaisesRegex(ValueError,'度量'):
            read({**base,'bounds':[0,0,float('nan'),4],'path':path})
        with self.assertRaisesRegex(ValueError,'指令'):
            read({**base,'path':path+'0 0 0 rg\n'})
        with self.assertRaisesRegex(ValueError,'样式'):
            read({**base,'runs':[{'run':1,'path':path}]},text)
        with patch.object(table_pdf,'_worker_request',return_value=b'{"status":3}'), patch.object(
                table_pdf.subprocess,'run') as spawn:
            self.assertIsNone(table_pdf._request_outlines(text,missing_ok=True))
            spawn.assert_not_called()

    def test_point_cache_binds_exact_styles_spacing_and_host_font_directory(self):
        first={'text':'AV','runs':[{'font':'ArialMT','tracking':0}],'kerns':[]}
        spaced={**first,'kerns':[[0,32]]}
        shape={'bounds':[0,1,2,3]}
        with patch.dict(table_pdf._glyph_cache,{},clear=True), patch.object(
                table_pdf,'_request_outlines',return_value=[shape]) as native:
            self.assertEqual(table_pdf._point_glyphs([first,first], 'directory-A'), [shape,shape])
            self.assertEqual(table_pdf._point_glyphs([spaced], 'directory-A'), [shape])
            self.assertEqual(table_pdf._point_glyphs([first], 'directory-B'), [shape])
            self.assertEqual(table_pdf._point_glyphs([first], 'directory-A'), [shape])
        self.assertEqual([call.args[0] for call in native.call_args_list], [
            {'directory':'directory-A','lines':[first]}, {'directory':'directory-A','lines':[spaced]},
            {'directory':'directory-B','lines':[first]}])

    def test_cell_weight_defaults_to_regular_and_has_a_distinct_cache_key(self):
        regular = [{'path':'regular'}]
        bold = [{'path':'bold'}]
        with patch.dict(table_pdf._glyph_cache,{},clear=True), patch.object(
                table_pdf,'_request_wpf',side_effect=[regular,bold]) as worker:
            self.assertEqual(table_pdf._glyphs(['中文','中文']),regular*2)
            self.assertEqual(table_pdf._glyphs(['中文'],bold=True),bold)
            self.assertEqual(table_pdf._glyphs(['中文'],bold=False),regular)
            self.assertEqual(table_pdf._glyphs(['中文'],bold=True),bold)
        self.assertEqual([call.args[0] for call in worker.call_args_list], [
            {'cells':['中文'],'family':None}, {'cells':['中文'],'family':None,'bold':True}])
        with self.assertRaisesRegex(ValueError,'字重'):
            table_pdf._glyphs(['中文'],bold=1)

    def test_old_worker_reply_cannot_satisfy_bold_request(self):
        shape = {'bounds':[0,0,8,4],'advance':9,'baseline':10,'path':'0 0 m\n4 4 l\nh\nf\n'}
        regular = {'cells':['中文'],'family':None}
        bold = {**regular,'bold':True}
        old_reply = json.dumps({'status':0,'outlines':[shape]}).encode('ascii')
        bold_reply = json.dumps({'status':0,'outlines':[shape],'bold':True}).encode('ascii')
        self.assertEqual(table_pdf._read_glyph_response(old_reply,regular,missing_ok=False),[shape])
        self.assertEqual(table_pdf._read_glyph_response(bold_reply,bold,missing_ok=False),[shape])
        with self.assertRaisesRegex(ValueError,'字重'):
            table_pdf._read_glyph_response(old_reply,bold,missing_ok=False)
        with self.assertRaisesRegex(ValueError,'字重'):
            table_pdf._read_glyph_response(bold_reply,regular,missing_ok=False)
        with patch.object(table_pdf,'_worker_request',return_value=old_reply), patch.object(
                table_pdf,'_stop_glyph_worker'), patch.object(table_pdf.subprocess,'run',
                    return_value=Mock(returncode=0,stdout=bold_reply)) as retry:
            self.assertEqual(table_pdf._request_wpf(bold),[shape])
        self.assertEqual(retry.call_args.args[0][-1],'--table-glyphs-daemon')
        self.assertEqual(json.loads(retry.call_args.kwargs['input']),bold)

    def test_directwrite_bold_trial_can_fall_back_to_bold_wpf(self):
        shape = [{'path':'bold-wpf'}]
        request = {'cells':['标题'],'family':None,'bold':True}
        with patch.dict('os.environ', {'PX_MENU_DIRECTWRITE_TABLE_TRIAL':'1'}), \
             patch.dict(table_pdf._glyph_cache,{},clear=True), patch.object(table_pdf,'_request_outlines',
                return_value=None) as native, patch.object(table_pdf,'_request_wpf',return_value=shape) as wpf:
            with self.assertLogs(table_pdf.log,level='WARNING'):
                self.assertEqual(list(table_pdf._table_outlines([['标题']],None,True)),[(('标题',True),shape[0])])
            native.assert_called_once_with(request,missing_ok=True)
            wpf.assert_called_once_with(request)

    def test_shrunk_cell_baseline_scales_proportionally_and_separated_rules_paint_under_text(self):
        # Wide cell shrinks to 20% scale; baseline offset must scale with the shrunk cell, not nominal_scale.
        model = {'schema': 3, 'canvas': {'width': 120, 'height': 60, 'resolution': 72,
                 'mode': 'RGB', 'depth': 8, 'profile': 'sRGB IEC61966-2.1'},
                 'table': [['WIDE']], 'style': {'font_size': 20, 'padding': 2, 'margin': 4, 'border_style': 'horizontal'}}
        # Asymmetric baseline: y=0, h=40, baseline=35 -> above=35, below=5 -> ratio=(35-5)/2=15.
        glyph = {'bounds': [0, 0, 2000, 40], 'baseline': 35, 'advance': 2000, 'path': '0 0 2000 40 re f'}
        with tempfile.TemporaryDirectory() as folder, patch.object(table_pdf, '_glyphs', return_value=[glyph]):
            path = Path(folder) / 'shrunk.pdf'
            layout = table_pdf._compose(model)
            ops = '\n'.join(layout.commands)
            # Horizontal rules must appear BEFORE the cell glyph /C0 Do so rules don't paint over text.
            self.assertLess(ops.index('re f'), ops.index('/C0 Do'))
            # The shrunk cell (y-center around 30) should stay centered, not pushed down by unscaled baseline offset.
            table_pdf.render(model, path)
            content = PdfReader(path).pages[0].get_contents().get_data().decode('ascii')
            import re
            match = re.search(r'([0-9.]+) 0 0 [0-9.]+ [0-9.]+ ([0-9.]+) cm /C0 Do', content)
            self.assertIsNotNone(match)
            scale, ty = float(match.group(1)), float(match.group(2))
            self.assertLess(scale, 0.1)
            # Center of cell is y=30; glyph height is 40*scale (~2px); ty should be near 29, not > 31.
            self.assertAlmostEqual(ty + 20 * scale, 30.0, delta=1.0)

    def test_multi_row_wrapped_table_uses_row_height_for_vertical_insets(self):
        # 12 rows in 360px height (30px/row) with padding=50: clamping vertical insets to
        # nominal row height (30/3 = 10px/side, 20px total + 9.6px text <= 30px) succeeds,
        # whereas clamping against full 360px height reserved 100px/row and overflowed.
        model = {'schema': 3, 'canvas': {'width': 300, 'height': 360, 'resolution': 72,
                 'mode': 'RGB', 'depth': 8, 'profile': 'sRGB IEC61966-2.1'},
                 'table': [[f'R{i}'] for i in range(12)],
                 'style': {'wrap': True, 'font_size': 8, 'padding': 50}}
        outline = {'bounds': [0, 0, 20, 8], 'advance': 20, 'baseline': 7, 'height': 9, 'line_count': 1, 'path': '0 0 20 8 re f'}
        with patch.object(table_pdf, '_wrapped_outlines', side_effect=lambda samples, *_: [outline] * len(samples)):
            layout = table_pdf.prepare_wrap(model)
            self.assertEqual(len(layout.rows), 13)
            self.assertAlmostEqual(layout.rows[-1], 360.0)

    def test_tags_mode_ignores_header_rule_and_single_row_grid_omits_header_rule(self):
        glyph = {'bounds': [0, 0, 10, 10], 'path': '0 0 10 10 re f'}
        with patch.object(table_pdf, '_glyphs', side_effect=lambda cells, **_: [glyph] * len(cells)):
            tags_model = {'schema': 3, 'canvas': {'width': 200, 'height': 100, 'resolution': 72,
                          'mode': 'RGB', 'depth': 8, 'profile': 'sRGB IEC61966-2.1'},
                          'table': [['A'], ['B']], 'style': {'mode': 'tags', 'header': True, 'header_rule': True, 'tag_border': False}}
            tags_ops = '\n'.join(table_pdf._compose(tags_model).commands)
            self.assertNotIn('re f', tags_ops)
            one_row = {'schema': 3, 'canvas': {'width': 200, 'height': 50, 'resolution': 72,
                       'mode': 'RGB', 'depth': 8, 'profile': 'sRGB IEC61966-2.1'},
                       'table': [['A']], 'style': {'border_style': 'none', 'header': True, 'header_rule': True}}
            one_ops = '\n'.join(table_pdf._compose(one_row).commands)
            self.assertNotIn('re f', one_ops)
