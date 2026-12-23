import copy
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from pypdf import PdfReader

from backend import point_text_pdf


def point_source():
    text = '中文 A\r中文 A'
    style = dict(fontPostScriptName='MicrosoftYaHei', fontAvailable=True, fill=True, ligature=True,
                 horizontalScale=100, verticalScale=100, baseline='normal', fontCaps='normal',
                 otbaseline='normal', figureStyle='normal', strikethrough='strikethroughOff', underline='underlineOff',
                 autoKern='metricsKern', leftAki=-1, rightAki=-1, dirOverride='dirOverrideDefault',
                 japaneseAlternate='defaultForm', autoLeading=True, size={'_unit':'pointsUnit','_value':12},
                 color={'_obj':'RGBColor','red':0,'grain':0,'blue':0})
    raw = {'textKey':text, 'orientation':{'_value':'horizontal'}, 'textShape':[{'char':{'_value':'paint'}}],
           'textClickPoint':{k:{'_unit':'percentUnit','_value':20} for k in ('horizontal','vertical')},
           'textStyleRange':[{'from':0,'to':len(text)+1,'textStyle':style}],
           'paragraphStyleRange':[{'from':0,'to':len(text)+1,'paragraphStyle':{
               'align':{'_value':'left'},'directionType':{'_value':'dirLeftToRight'},'autoLeadingPercentage':1.5}}]}
    return {'schema':1,'canvas':{'width':500,'height':400,'resolution':300,'mode':'RGB','depth':8,
                                'profile':'sRGB IEC61966-2.1'},'layer':{'text':raw}}


class PointTextPdfTests(unittest.TestCase):
    def test_point_coordinates_leading_previous_frame_and_atomic_output(self):
        model = point_source()
        outline = dict(bounds=[0,20,80,70],advance=84,baseline=90,path='0 20 m 80 20 l 80 90 l h f')
        stages = []
        with tempfile.TemporaryDirectory() as folder, patch.object(point_text_pdf,'_glyphs',return_value=[outline]) as glyphs:
            path = Path(folder)/'text.pdf'
            plan = point_text_pdf.layout(model,extended=False)
            self.assertEqual(point_text_pdf.render(model,plan,path,progress=stages.append),[98,43,142,157])
            glyphs.assert_called_once_with(['中文 A'],text_family='Microsoft YaHei')
            self.assertEqual(stages[-1],'文字已排版 2/2 行')
            reader = PdfReader(path)
            self.assertEqual(len(reader.pages),1)
            self.assertAlmostEqual(float(reader.pages[0].mediabox.width),44*72/300)
            self.assertEqual(reader.pages[0].get_contents().get_data().count(b'h f'),2)
            previous = [80,20,200,200]
            self.assertEqual(point_text_pdf.render(model,plan,Path(folder)/'edit.pdf',previous),previous)
            with self.assertRaises(FileExistsError):
                point_text_pdf.render(model,plan,path)

    def test_unavailable_glyph_leaves_no_partial_pdf(self):
        model = point_source()
        with tempfile.TemporaryDirectory() as folder, patch.object(point_text_pdf,'_glyphs',return_value=None):
            path = Path(folder)/'text.pdf'
            self.assertIsNone(point_text_pdf.render(model,point_text_pdf.layout(model,extended=False),path))
            self.assertFalse(path.exists())

    def test_rich_styles_boxes_warp_and_unverified_fonts_keep_host_composition(self):
        for override in ({'tracking':20},{'syntheticBold':True},{'fontPostScriptName':'PrivateFont'},
                         {'futureTypographyFeature':1}):
            model = point_source()
            model['layer']['text']['textStyleRange'][0]['textStyle'].update(override)
            self.assertIsNone(point_text_pdf.layout(model,extended=False))
        for override in ({'textKey':'مرحبا'},{'textKey':'😀'},{'textShape':[{'char':{'_value':'box'}}]},
                         {'transform':{'xy':.25}},{'warp':{'warpStyle':{'_value':'warpArc'}}}):
            model = point_source()
            model['layer']['text'].update(override)
            self.assertIsNone(point_text_pdf.layout(model,extended=False))
            self.assertIsNone(point_text_pdf.layout(model))
        model = point_source()
        rows = model['layer']['text']['textStyleRange']
        second = copy.deepcopy(rows[0])
        second['textStyle']['size']['_value'] = 30
        rows.append(second)
        self.assertIsNone(point_text_pdf.layout(model,extended=False))

    def test_default_layout_uses_directwrite_for_point_and_paragraph_box_with_opt_out(self):
        model = point_source()
        model['layer']['text']['textStyleRange'][0]['textStyle']['impliedLeading'] = {'_unit':'pointsUnit','_value':18}
        self.assertIsInstance(point_text_pdf.layout(model), point_text_pdf.PointPlan)
        with patch.dict('os.environ', {'PX_MENU_DIRECTWRITE_POINT_TRIAL':'0'}):
            self.assertIsInstance(point_text_pdf.layout(model), tuple)

        box_model = point_source()
        raw = box_model['layer']['text']
        raw['textKey'] = '第一段文字\r\r第二段'
        # Photoshop stores raw textShape[0].bounds in points: 52.8×43.2 pt @ 300 PPI = 220×180 px.
        raw['textShape'] = [{'char':{'_value':'box'},'bounds':{'left':0,'top':0,'right':52.8,'bottom':43.2}}]
        raw['textStyleRange'][0]['to'] = len(raw['textKey']) + 1
        raw['paragraphStyleRange'][0]['to'] = len(raw['textKey']) + 1
        raw['paragraphStyleRange'][0]['paragraphStyle']['spaceAfter'] = {'_unit':'pixelsUnit','_value':10}
        plan = point_text_pdf.layout(box_model)
        self.assertIsInstance(plan, point_text_pdf.BoxPlan)
        self.assertAlmostEqual(plan.left, 100)
        self.assertAlmostEqual(plan.top, 80)
        self.assertAlmostEqual(plan.width, 220)
        self.assertAlmostEqual(plan.height, 180)
        self.assertEqual(len(plan.paragraphs), 3)
        self.assertIsNone(plan.paragraphs[1].shape)
        self.assertAlmostEqual(plan.paragraphs[0].shape['width'], 220)
        self.assertEqual(plan.paragraphs[0].shape['align'], 'left')
        # Explicit pixelsUnit bounds stay in pixels without double-scaling.
        px_model = copy.deepcopy(box_model)
        px_model['layer']['text']['textShape'][0]['bounds'] = {
            k: {'_unit': 'pixelsUnit', '_value': v} for k, v in (('left', 0), ('top', 0), ('right', 220), ('bottom', 180))}
        px_plan = point_text_pdf.layout(px_model)
        self.assertAlmostEqual(px_plan.width, 220)
        self.assertAlmostEqual(px_plan.height, 180)

        outlines = [
            {'bounds':[0,2,180,36],'advance':180,'baseline':30,'height':40,'line_count':1,'runs':[{'run':0,'path':'m f'}]},
            {'bounds':[0,2,90,36],'advance':90,'baseline':30,'height':40,'line_count':1,'runs':[{'run':0,'path':'l f'}]},
        ]
        with tempfile.TemporaryDirectory() as folder, patch.object(point_text_pdf,'_point_glyphs',return_value=outlines):
            path = Path(folder)/'box.pdf'
            bounds = point_text_pdf.render(box_model, plan, path)
            self.assertIsNotNone(bounds)
            self.assertTrue(path.is_file())
            for bad in ([0,2,221,36], [0,2,90,50], [-1,2,90,36]):
                with self.subTest(bounds=bad), patch.object(point_text_pdf,'_point_glyphs',
                        return_value=[outlines[0], {**outlines[1], 'bounds':bad}]):
                    self.assertIsNone(point_text_pdf.render(box_model,plan,Path(folder)/'outside.pdf'))
                    self.assertFalse((Path(folder)/'outside.pdf').exists())
            # Overflowing box falls back cleanly to host compositor.
            tall_outlines = [
                {**outlines[0], 'height': 140},
                {**outlines[1], 'height': 140},
            ]
            with patch.object(point_text_pdf,'_point_glyphs',return_value=tall_outlines):
                self.assertIsNone(point_text_pdf.render(box_model, plan, Path(folder)/'overflow.pdf'))
                self.assertFalse((Path(folder)/'overflow.pdf').exists())

    def test_trial_exact_fonts_mixed_runs_tracking_and_utf16(self):
        model = point_source()
        raw = model['layer']['text']
        raw['textKey'] = 'AV 中𠀀\rB'
        style = raw['textStyleRange'][0]['textStyle']
        variant = {**style, 'fontPostScriptName':'CustomDisplay-BoldItalic', 'tracking':23,
                   'color':{'_obj':'RGBColor','red':255,'grain':0,'blue':0},
                   'size':{'_unit':'pointsUnit','_value':18}}
        raw['textStyleRange'] = [
            {'from':0,'to':2,'textStyle':style},
            {'from':2,'to':7,'textStyle':variant},
            {'from':7,'to':9,'textStyle':style},
        ]
        raw['paragraphStyleRange'][0]['to'] = 9
        self.assertIsNone(point_text_pdf.layout(model,extended=False))
        plan = point_text_pdf.layout(model,extended=True)
        first, second = plan.lines
        self.assertEqual(first.shape['text'],'AV 中𠀀')
        self.assertEqual(first.shape['kerns'],[])
        self.assertEqual(second.shape['kerns'],[])
        self.assertEqual([(run['from'],run['to']) for run in first.shape['runs']],[(0,2),(2,6)])
        self.assertEqual(first.shape['runs'][1]['font'],'CustomDisplay-BoldItalic')
        self.assertEqual(first.shape['runs'][1]['tracking'],23)
        self.assertAlmostEqual(first.shape['runs'][1]['size'],75)
        self.assertAlmostEqual(first.baseline,80)
        self.assertAlmostEqual(second.baseline,155)
        shape={'bounds':[0,2,100,30],'advance':104,'baseline':35}
        outlines=[{**shape,'runs':[{'run':0,'path':'m f'},{'run':1,'path':'l f'}]},
                  {**shape,'runs':[{'run':0,'path':'c f'}]}]
        with patch.object(point_text_pdf,'_point_glyphs',return_value=outlines) as glyphs, patch.object(
                point_text_pdf,'_save_pdf',return_value=[98,45,202,154]) as save:
            self.assertEqual(point_text_pdf.render(model,plan,Path('out.pdf'),directory=Path('ps-fonts')),
                             [98,45,202,154])
        glyphs.assert_called_once_with([first.shape,second.shape],Path('ps-fonts'))
        self.assertEqual(save.call_args.args[2], [
            'q 1 0 0 1 100 45 cm','0 0 0 rg','m f','1 0 0 rg','l f','Q',
            'q 1 0 0 1 100 120 cm','0 0 0 rg','c f','Q'])

    def test_trial_preserves_host_fallback_for_unavailable_or_complex_composition(self):
        model = point_source()
        raw = model['layer']['text']
        raw['textStyleRange'][0]['textStyle']['fontPostScriptName'] = 'PrivateFont'
        plan = point_text_pdf.layout(model,extended=True)
        with patch.object(point_text_pdf,'_point_glyphs',return_value=None), patch.object(
                point_text_pdf,'_save_pdf') as save:
            self.assertIsNone(point_text_pdf.render(model,plan,Path('no-output.pdf')))
            save.assert_not_called()
        for key, value in (
                ('orientation','vertical'), ('textKey','العربية'), ('textKey','A\ufe00'),
                ('textShape',[{'char':'box'}]), ('warp',{'warpStyle':'warpArc'}),
                ('kerningRange',[{'_obj':'kerningRange','from':0,'to':1,'kerning':20}]),
                ('kerningRange',[{'_obj':'kerningRange','from':5,'to':6,'kerning':20}])):
            candidate=copy.deepcopy(model)
            candidate['layer']['text'][key]=value
            self.assertIsNone(point_text_pdf.layout(candidate,extended=True))
        for key, value in (('kinsoku','burasagariStandard'),('mojiKumiName','Unverified'),('startIndent',2)):
            candidate=copy.deepcopy(model)
            paragraph=candidate['layer']['text']['paragraphStyleRange'][0]['paragraphStyle']
            paragraph['burasagari' if key=='kinsoku' else key]=value
            self.assertIsNone(point_text_pdf.layout(candidate,extended=True))

    def test_native_trial_accepts_photoshop_paragraph_enum_and_preserves_existing_route(self):
        model = point_source()
        paragraph = model['layer']['text']['paragraphStyleRange'][0]['paragraphStyle']
        paragraph['mojiKumiName'] = {'_enum':'mojiKumiName', '_value':'Photoshop6MojiKumiSet2'}
        with patch.dict('os.environ', {'PX_MENU_DIRECTWRITE_POINT_TRIAL':'1'}):
            native = point_text_pdf.layout(model)
            self.assertIsInstance(native, point_text_pdf.PointPlan)
            simple = point_text_pdf.layout(model, extended=False)
            with patch.object(point_text_pdf, '_point_glyphs', return_value=None), patch.object(
                    point_text_pdf, '_render_simple', return_value=[1,2,3,4]) as existing:
                path = Path('existing.pdf')
                self.assertEqual(point_text_pdf.render(model, native, path), [1,2,3,4])
                existing.assert_called_once_with(model, simple, path, None, None)
            with patch.object(point_text_pdf, '_native_layout', return_value=None):
                self.assertEqual(point_text_pdf.layout(model), simple)

    def test_trial_rejects_style_split_inside_surrogate_pair(self):
        model = point_source()
        raw = model['layer']['text']
        raw['textKey'] = 'A𠀀B'
        style = raw['textStyleRange'][0]
        raw['textStyleRange'] = [{**style,'to':2},{**style,'from':2,'to':5}]
        raw['paragraphStyleRange'][0]['to'] = 5
        self.assertIsNone(point_text_pdf.layout(model,extended=True))

    @unittest.skipUnless(os.name == 'nt' and os.environ.get('PX_MENU_TEST_GLYPH_OUTLINE_EXE'),
                         'set PX_MENU_TEST_GLYPH_OUTLINE_EXE to the private native build')
    def test_native_manual_pairs_change_only_explicit_advances(self):
        executable = os.environ['PX_MENU_TEST_GLYPH_OUTLINE_EXE']

        def outline(dpi, text, pairs=(), tracking=0):
            model = point_source()
            model['canvas']['resolution'] = dpi
            raw = model['layer']['text']
            raw['textKey'] = text
            raw['textStyleRange'][0]['to'] = raw['paragraphStyleRange'][0]['to'] = len(text)+1
            raw['textStyleRange'][0]['textStyle'].update(
                fontPostScriptName='ArialMT', textLanguage='englishLanguage', tracking=tracking)
            if pairs:
                style = raw['textStyleRange'][0]['textStyle']
                left_values = {caret-1:value for caret, value in pairs}
                cuts = sorted({0,len(text)+1,*left_values,*(left+1 for left in left_values)})
                raw['textStyleRange'] = [
                    {'from':lo,'to':hi,'textStyle':{**style,'autoKern':{
                        '_enum':'autoKern','_value':'manual' if lo in left_values else 'metricsKern'}}}
                    for lo,hi in zip(cuts,cuts[1:])]
                raw['kerningRange'] = [
                    {'_obj':'kerningRange','from':left,'to':left+1,'kerning':value}
                    for left,value in left_values.items()]
            plan = point_text_pdf.layout(model, extended=True)
            self.assertIsInstance(plan, point_text_pdf.PointPlan)
            payload = {'directory':'', 'lines':[plan.lines[0].shape]}
            result = subprocess.run(
                [executable, '--glyph-outlines'], input=json.dumps(payload).encode('ascii')+b'\n',
                capture_output=True, check=True, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
            return json.loads(result.stdout)

        def accepted(dpi, text, pairs=(), tracking=0):
            reply = outline(dpi, text, pairs, tracking)
            self.assertEqual(reply['status'], 0, reply)
            return reply['outlines'][0]

        for dpi in (72, 300):
            with self.subTest(dpi=dpi):
                size = 12*dpi/72
                a = accepted(dpi, 'A')['advance']
                v = accepted(dpi, 'V')['advance']
                auto = accepted(dpi, 'AVA')['advance']
                pair_width = accepted(dpi, 'AV')['advance'] + accepted(dpi, 'VA')['advance'] - v
                self.assertAlmostEqual(auto, pair_width, delta=.005)
                self.assertLess(auto, 2*a+v)
                self.assertAlmostEqual(
                    accepted(dpi, 'AVA', tracking=35)['advance'], auto+3*size*.035, delta=.005)

                no_kern = accepted(dpi, 'AVA', [(1, 0), (2, 0)], tracking=35)
                self.assertAlmostEqual(no_kern['advance'], 2*a+v+3*size*.035, delta=.005)
                adjusted = accepted(dpi, 'AVA', [(1, 0), (2, 100)], tracking=35)
                self.assertAlmostEqual(adjusted['advance']-no_kern['advance'], size*.1, delta=.005)
                self.assertAlmostEqual(adjusted['bounds'][2]-no_kern['bounds'][2], size*.1, delta=.005)
                mixed = accepted(dpi, 'AVA', [(1, -120), (2, 100)])
                self.assertAlmostEqual(mixed['advance'], 2*a+v-size*.02, delta=.005)

                partial = outline(dpi, 'AVA', [(2, 0)])
                self.assertEqual(partial['status'], 3, partial)
                self.assertNotIn('outlines', partial)
                clipped = outline(dpi, 'AVA', [(1, -900), (2, 0)])
                self.assertEqual(clipped['status'], 3, clipped)
                self.assertNotIn('outlines', clipped)

    def test_trial_maps_photoshop_left_pairs_across_real_mode_split(self):
        model = point_source()
        model['canvas']['resolution'] = 72
        raw = model['layer']['text']
        raw['textKey'] = 'AVA'
        raw['paragraphStyleRange'][0]['to'] = 4
        style = {**raw['textStyleRange'][0]['textStyle'], 'fontPostScriptName':'ArialMT',
                 'fontStyleName':'Regular','textLanguage':'englishLanguage'}
        # Photoshop 24.0.1 readback after ordinary text.apply, .613, 72 DPI.
        raw['textStyleRange'] = [
            {'from':lo,'to':hi,'textStyle':{**style,'autoKern':{'_enum':'autoKern','_value':mode}}}
            for lo,hi,mode in [(0,2,'manual'),(2,4,'metricsKern')]]
        raw['kerningRange'] = [
            {'_obj':'kerningRange','from':lo,'to':hi,'kerning':amount}
            for lo,hi,amount in [(0,1,-120),(1,2,100)]]
        shape = point_text_pdf.layout(model,extended=True).lines[0].shape
        self.assertEqual(shape,{'text':'AVA','kerns':[[0,-120],[1,100]],'runs':[
            {'from':0,'to':3,'font':'ArialMT','size':12,'tracking':0,'locale':'en-US'}]})
        self.assertIsNone(point_text_pdf.layout(model,extended=False))

        for edit in ({'fontPostScriptName':'Arial-BoldMT'}, {'fontStyleName':'Bold'},
                     {'size':{'_unit':'pointsUnit','_value':13}}, {'tracking':5},
                     {'color':{'_obj':'RGBColor','red':255,'grain':0,'blue':0}}):
            with self.subTest(edit=edit):
                candidate = copy.deepcopy(model)
                candidate['layer']['text']['textStyleRange'][1]['textStyle'].update(edit)
                self.assertIsNone(point_text_pdf.layout(candidate,extended=True))

        legacy = copy.deepcopy(model)
        legacy['schema'] = 2
        self.assertIsNone(point_text_pdf.layout(legacy,extended=True))
        right_based = copy.deepcopy(model)
        for row in right_based['layer']['text']['kerningRange']:
            row['from'] += 1
            row['to'] += 1
        self.assertIsNone(point_text_pdf.layout(right_based,extended=True))
        manual_without_row = copy.deepcopy(model)
        manual_without_row['layer']['text']['kerningRange'].pop(0)
        self.assertIsNone(point_text_pdf.layout(manual_without_row,extended=True))

        ranges = raw['kerningRange']
        raw['kerningRange'] = [{**ranges[0], 'to':2, 'kerning':0}]
        self.assertEqual(point_text_pdf.layout(model,extended=True).lines[0].shape['kerns'],[[0,0],[1,0]])

    def test_trial_optical_kerning_keeps_host_composition(self):
        model = point_source()
        model['layer']['text']['textStyleRange'][0]['textStyle']['autoKern'] = 'opticalKern'
        self.assertIsNone(point_text_pdf.layout(model, extended=True))
        self.assertIsNone(point_text_pdf.layout(model, extended=False))

    def test_trial_cjk_private_face_with_tracking_and_manual_pair_at_both_resolutions(self):
        for dpi in (72,300):
            with self.subTest(dpi=dpi):
                model = point_source()
                model['canvas']['resolution'] = dpi
                raw = model['layer']['text']
                raw['textKey'] = '中文'
                raw['textStyleRange'][0]['to'] = raw['paragraphStyleRange'][0]['to'] = 3
                style = {**raw['textStyleRange'][0]['textStyle'],
                         'fontPostScriptName':'AdobeSongStd-Light','fontName':'Adobe Song Std',
                         'tracking':31,'textLanguage':{'_value':'chineseLanguage'}}
                raw['textStyleRange'] = [
                    {'from':0,'to':1,'textStyle':{**style,'autoKern':'manual'}},
                    {'from':1,'to':3,'textStyle':style}]
                raw['kerningRange'] = [{'_obj':'kerningRange','from':0,'to':1,'kerning':-120}]
                plan = point_text_pdf.layout(model,extended=True)
                shape = plan.lines[0].shape
                self.assertEqual(shape['text'],'中文')
                self.assertEqual(shape['kerns'],[[0,-120]])
                self.assertEqual(shape['runs'],[
                    {'from':0,'to':2,'font':'AdobeSongStd-Light','size':12*dpi/72,
                     'tracking':31,'locale':'zh-CN'}])
                self.assertIsNone(point_text_pdf.layout(model,extended=False))
