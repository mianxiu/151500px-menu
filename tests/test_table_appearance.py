import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import call, patch

from pypdf import PdfReader

from backend import table_pdf, text_object


class TableAppearanceTests(unittest.TestCase):
    @staticmethod
    def model(style=None, rows=None):
        result = {'schema': 3, 'canvas': {'width': 124, 'height': 96, 'resolution': 72,
                  'mode': 'RGB', 'depth': 8, 'profile': 'sRGB IEC61966-2.1'},
                  'table': rows if rows is not None else [['', ''], ['', ''], ['', '']]}
        if style is not None:
            result['style'] = style
        return result

    def draw(self, style, rows=None):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'table.pdf'
            table_pdf.render(self.model(style, rows), path)
            return PdfReader(path).pages[0].get_contents().get_data().decode('ascii').splitlines()

    def test_five_border_presets_keep_strokes_inside_the_page(self):
        outer = '0.5 0.5 123 95 re S'
        vertical = '61.5 0 1 96 re f'
        middle = ['0 31.5 124 1 re f', '0 63.5 124 1 re f']
        ends = ['0 0 124 1 re f', '0 95 124 1 re f']
        expected = {'grid': {outer, vertical, *middle}, 'horizontal': {*ends, *middle},
                    'three-line': {*ends, middle[0]}, 'outer': {outer}, 'none': set()}
        for style, commands in expected.items():
            with self.subTest(style=style):
                drawn = {line for line in self.draw({'border_style': style}) if line.endswith((' re f', ' re S'))}
                self.assertEqual(drawn, commands)

    def test_outer_and_horizontal_borders_remain_structural_with_cell_margins(self):
        for style in ('outer', 'horizontal', 'none'):
            with self.subTest(style=style):
                content = self.draw({'margin_sides': [2, 3, 4, 5], 'border_style': style,
                                     'border_width': 2, 'border_color': [0, 0, 255]})
                strokes = [line for line in content if line.endswith(' re S')]
                self.assertEqual(strokes, ['1 1 122 94 re S'] if style == 'outer' else [])
                self.assertEqual(content.count('0 0 1 RG 2 w'), int(style == 'outer'))
                self.assertEqual(content.count('0 0 1 rg'), int(style == 'horizontal'))
                self.assertEqual('0 31 124 2 re f' in content, style == 'horizontal')

    def test_header_overrides_color_and_weight_only_on_the_first_row(self):
        style = {'header': True, 'header_bold': True, 'header_rule': True,
                 'header_fill': [255, 0, 0], 'header_text_color': [0, 255, 0],
                 'fill': [210, 210, 210], 'text_color': [0, 0, 255],
                 'font_family': 'Arial', 'border_style': 'none'}
        normal = {'bounds': [0, 0, 10, 10], 'baseline': 8, 'path': '0 0 10 10 re f'}
        bold = {'bounds': [0, 0, 12, 12], 'baseline': 9, 'path': '0 0 12 12 re f'}
        with patch.object(table_pdf, '_glyphs', side_effect=[[normal], [bold]]) as glyphs:
            content = self.draw(style,[['A', ''], ['A', ''], ['', '']])
        self.assertEqual(glyphs.call_args_list, [call(['A'], text_family='Arial'), call(['A'], text_family='Arial', bold=True)])
        self.assertIn('1 0 0 rg', content)
        self.assertIn('0 0 124 32 re f', content)
        self.assertIn('0 31.5 124 1 re f', content)
        self.assertTrue(any(line.startswith('q 0 1 0 rg ') and line.endswith('/C1 Do Q') for line in content))
        self.assertTrue(any(line.startswith('q 0 0 1 rg ') and line.endswith('/C0 Do Q') for line in content))
        model = self.model(style)
        self.assertEqual(text_object.read(text_object.write('', model)), model)
        self.assertEqual(self.draw({**style, 'header': False}),
                         self.draw({key: value for key, value in style.items() if not key.startswith('header')}))

    def test_header_and_body_keep_the_opt_in_glyph_engine(self):
        outline = {'bounds': [0, 0, 10, 10], 'path': '0 0 10 10 re f'}
        with patch.dict(os.environ, {'PX_MENU_DIRECTWRITE_TABLE_TRIAL': '1'}), \
                patch.object(table_pdf, '_directwrite_table_glyphs', return_value=[outline]) as native, \
                patch.object(table_pdf, '_glyphs') as legacy:
            self.draw({'header': True, 'header_bold': True}, [['Header'], ['Body']])
        self.assertEqual(native.call_args_list, [
            call(['Body']),
            call(['Header'], text_family=None, bold=True),
        ])
        legacy.assert_not_called()

    def test_three_line_single_row_has_two_distinct_terminal_lines(self):
        content = self.draw({'header': True, 'header_rule': True, 'border_style': 'three-line'}, [['', '']])
        self.assertEqual([line for line in content if line.endswith(' re f')], ['0 0 124 1 re f', '0 95 124 1 re f'])

    def test_explicit_border_width_can_use_the_full_range_in_normal_cells(self):
        content = self.draw({'border_style': 'horizontal', 'border_width': 12})
        self.assertIn('0 26 124 12 re f', content)
        self.assertIn('0 84 124 12 re f', content)

    def test_borderless_tags_keep_round_fills_text_and_empty_cells_transparent(self):
        style = {'mode': 'tags', 'fill': [100, 120, 140], 'radius': 9}
        rows = [['Tag', '']]
        glyph = {'bounds': [0, 0, 12, 10], 'baseline': 8, 'path': '0 0 12 10 re f'}
        with patch.object(table_pdf, '_glyphs', return_value=[glyph]):
            legacy = self.draw(style, rows)
            strokeless = self.draw({**style, 'tag_border': False}, rows)
        color = '0.392157 0.470588 0.54902 rg'
        self.assertEqual(strokeless.count(color), 1)
        self.assertTrue(any(line.endswith('c h f') for line in strokeless))
        self.assertTrue(any(line.endswith('/C0 Do Q') for line in strokeless))
        self.assertTrue(any(line.endswith('c h S') for line in legacy))
        self.assertFalse(any(line.endswith(' S') for line in strokeless))
        model = self.model({**style, 'tag_border': False}, rows)
        self.assertEqual(text_object.read(text_object.write('',model)),model)
        with self.assertRaises(ValueError):
            text_object.source(self.model({**style, 'tag_border': 0}, rows))

    def test_style_defaults_and_new_fields_validation(self):
        old = self.model()
        self.assertEqual(text_object.read(text_object.write('',old)),old)
        self.assertEqual(self.draw(None),self.draw({'header': False, 'border_style': 'grid'}))
        for style in ({'header': 1}, {'header_bold': 'true'}, {'header_rule': 1},
                      {'header_fill': None}, {'header_text_color': [0, False, 255]}, {'border_color': [1, 2]},
                      {'border_style': 'dashed'}, {'border_width': True}, {'border_width': .49},
                      {'border_width': 12.01}, {'border_width': float('nan')}, {'unknown': 0},
                      {'mode': 'flow-tags', 'wrap': True},
                      {'mode': 'tags', 'merges': [[0, 0, 1, 2]]},
                      {'merges': [[0, 0, 1, 1]]},
                      {'merges': [[0, 0, 1, 2], [0, 1, 2, 1]]},
                      {'merges': [[0, 0, 4, 1]]},
                      {'flow_align': 'top'}, {'gap_x': -1}, {'gap_y': 20000}, {'pill': 1},
                      {'first_column_header': 'yes'},
                      {'cell_text_colors': {'0,9': [0, 0, 0]}},
                      {'cell_bolds': ['0,0', '0,0']}):
            with self.subTest(style=style), self.assertRaises(ValueError):
                text_object.source(self.model(style))

    def test_flow_tags_layout_wrap_pill_and_per_cell_colors(self):
        short_glyph = {'bounds': [0, 0, 160, 80], 'baseline': 64, 'advance': 160, 'path': '0 0 160 80 re f'}
        wide_glyph = {'bounds': [0, 0, 620, 80], 'baseline': 64, 'advance': 620, 'path': '0 0 620 80 re f'}
        rows = [['新品', '限时立减50元'], ['包邮', '']]
        style = {
            'mode': 'flow-tags', 'pill': True, 'flow_wrap': True, 'flow_align': 'center',
            'gap_x': 8, 'gap_y': 6, 'padding_sides': [4, 10, 4, 10],
            'fill': [232, 240, 254], 'tag_border': False,
            'cell_fills': {'0,0': [252, 235, 238]},
            'cell_text_colors': {'0,0': [182, 42, 66]},
            'cell_border_colors': {'0,1': [56, 108, 212]},
            'cell_bolds': ['0,0'],
        }
        model = self.model(style, rows)
        self.assertEqual(text_object.read(text_object.write('', model)), model)
        with patch.object(table_pdf, '_glyphs', side_effect=[[wide_glyph, short_glyph], [short_glyph]]):
            content = self.draw(style, rows)
        self.assertTrue(any(' c' in line for line in content))
        self.assertTrue(any(line.endswith(' f') for line in content))
        self.assertTrue(any(line.endswith(' S') for line in content))
        with self.assertRaisesRegex(ValueError, '请先输入标签文字'):
            text_object.source(self.model({'mode': 'flow-tags'}, [['', ' ']]))

    def test_merged_cells_skip_interior_gridlines_and_support_first_column(self):
        glyph = {'bounds': [0, 0, 100, 80], 'baseline': 64, 'advance': 100, 'path': '0 0 100 80 re f'}
        rows = [['标题通栏', '被覆盖'], ['分类A', '值1'], ['被覆盖', '值2']]
        style = {
            'mode': 'grid',
            'border_style': 'grid',
            'header': True,
            'first_column_header': True,
            'first_column_bold': True,
            'first_column_fill': [240, 242, 248],
            'merges': [[0, 0, 1, 2], [1, 0, 2, 1]],
        }
        model = self.model(style, rows)
        self.assertEqual(text_object.read(text_object.write('', model)), model)
        with patch.object(table_pdf, '_glyphs', side_effect=[[glyph, glyph], [glyph, glyph]]) as mock_glyphs:
            content = self.draw(style, rows)
        requested_texts = [t for c in mock_glyphs.call_args_list for t in c.args[0]]
        self.assertNotIn('被覆盖', requested_texts)
        self.assertIn('标题通栏', requested_texts)
        self.assertIn('分类A', requested_texts)
        self.assertNotIn('61.5 0 1 96 re f', content)
        self.assertNotIn('61.5 0 1 32 re f', content)
        self.assertIn('61.5 32 1 32 re f', content)
        self.assertIn('61.5 64 1 32 re f', content)
        self.assertNotIn('0 63.5 62 1 re f', content)
        self.assertIn('62 63.5 62 1 re f', content)


if __name__=='__main__':
    unittest.main()
