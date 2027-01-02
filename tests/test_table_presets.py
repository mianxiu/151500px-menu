import json
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock

from backend import text_object, typeset_settings
from backend.menu_tools import MenuTools


class TablePresetTests(unittest.TestCase):
    def test_builtins_and_custom_library_round_trip_without_layout_or_document_data(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'table-presets.json'
            builtins = typeset_settings.load_table_presets(path)
            self.assertEqual(len(builtins), len(typeset_settings.TABLE_PRESETS))
            self.assertIn('流式胶囊标签', builtins)
            self.assertIn('规格键值卡片', builtins)
            for item in builtins.values():
                self.assertTrue(item['builtin'])
                text_object.table_style(item['style'], 0)
            style = {'mode': 'tags', 'tag_border': False, 'fill': [150, 130, 90], 'radius': 12}
            saved, name = typeset_settings.edit_table_presets(path, {'action': 'save', 'name': ' 标签 ', 'style': style})
            self.assertEqual(name, '标签')
            self.assertEqual(saved['标签'], {'builtin': False, 'style': style})
            self.assertEqual(json.loads(path.read_text('utf-8')), {'标签': style})
            self.assertEqual(typeset_settings.load_table_presets(path), saved)
            for update in ({'action': 'save', 'name': '标签', 'style': {}},
                           {'action': 'save', 'name': '同列', 'style': {'weights': [1024]}},
                           {'action': 'save', 'name': '行高', 'style': {'wrap': True, 'row_weights': [1,2]}},
                           {'action': 'save', 'name': '单元格底色', 'style': {'cell_fills': {'0,0': [255, 0, 0]}}},
                           {'action': 'save', 'name': '合并', 'style': {'merges': [[0, 0, 1, 2]]}},
                           {'action': 'save', 'name': '单元格字色', 'style': {'cell_text_colors': {'0,0': [255, 0, 0]}}},
                           {'action': 'save', 'name': '文字', 'style': {'cells': [['原稿']] }},
                           {'action': 'rename', 'name': '标签', 'new_name': next(iter(builtins))},
                           {'action': 'delete', 'name': next(iter(builtins))}):
                old = path.read_bytes()
                with self.subTest(update=update), self.assertRaises(ValueError):
                    typeset_settings.edit_table_presets(path, update)
                self.assertEqual(path.read_bytes(), old)
            renamed, name = typeset_settings.edit_table_presets(path, {'action': 'rename', 'name': '标签', 'new_name': ' 说明 '})
            self.assertEqual(name, '说明')
            self.assertNotIn('标签', renamed)
            self.assertEqual(renamed['说明']['style'], style)
            deleted, name = typeset_settings.edit_table_presets(path, {'action': 'delete', 'name': '说明'})
            self.assertEqual(name, '')
            self.assertEqual(deleted, builtins)

    def test_corrupt_existing_library_is_not_overwritten(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'table-presets.json'
            path.write_bytes(b'{"existing":')
            self.assertEqual(len(typeset_settings.load_table_presets(path)), len(typeset_settings.TABLE_PRESETS))
            with self.assertRaisesRegex(ValueError, '原文件已保留'):
                typeset_settings.edit_table_presets(path, {'action': 'save', 'name': '自定义', 'style': {}})
            self.assertEqual(path.read_bytes(), b'{"existing":')


class TablePresetMenuTests(unittest.IsolatedAsyncioTestCase):
    async def test_preferences_forwards_current_menu_mutations_without_opening_a_document(self):
        with tempfile.TemporaryDirectory() as folder:
            desktop = SimpleNamespace(visible=True, typeset_open=True, menu_epoch=8, event=Mock())
            app = SimpleNamespace(runtime=Path(folder), desktop=desktop, bridge=Mock())
            tools = MenuTools(app)
            tools.epoch = 8
            cmd = {'action': 'save', 'name': '内部样式', 'style': {'border_style': 'none'}}

            async def call(epoch, command):
                return await tools.preferences({'menu_epoch': epoch, 'params': {'table_preset': command}})

            with self.assertRaises(ValueError):
                await call(7, cmd)
            self.assertFalse((app.runtime / 'table-presets.json').exists())
            result = await call(8, cmd)
            self.assertEqual(result['selected'], '内部样式')
            self.assertTrue(desktop.event.call_args.args[0]['ok'])
            self.assertEqual(desktop.event.call_args.args[0]['domain'], 'table')
            with self.assertRaises(ValueError):
                await call(8, cmd)
            self.assertFalse(desktop.event.call_args.args[0]['ok'])
            self.assertFalse((app.runtime / 'typeset-styles.json').exists())
            self.assertFalse((app.runtime / 'typeset-view.json').exists())
            app.bridge.assert_not_called()


if __name__=='__main__':
    unittest.main()
