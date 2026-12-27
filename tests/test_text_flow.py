import unittest

from tools.text_flow import Frame, layout, read_source, store_source


def fixed_width(text, style):
    return len(text) * style["size"]


def sample(text):
    return dict(text=text, leading=24, base="body", styles={
        "body": dict(font="MyriadPro-Regular", size=10, color=[0, 0, 0]),
        "title": dict(parent="body", size=15),
        "red": dict(color=[240, 0, 0]),
    })


class TextFlowTests(unittest.TestCase):
    def test_word_can_move_to_a_wider_frame_without_losing_the_prefix(self):
        story = sample("第一行 nextword")
        frames = [Frame(0, 0, 40, 2), Frame(50, 0, 20, 1), Frame(80, 0, 80, 1)]
        result = layout(story, frames, fixed_width)
        self.assertEqual([(f["start"], f["end"]) for f in result["frames"]], [(0, 4), (4, 4), (4, 12)])
        self.assertIsNone(result["overflow"])
        with self.assertRaisesRegex(ValueError, "长词"):
            layout(story, frames[:2], fixed_width)

    def test_reflow_between_different_widths_keeps_source_and_empty_frames(self):
        story = sample("一二三四五六七八九")
        frames = [Frame(5, 7, 30, 1), Frame(70, 10, 20, 2), Frame(0, 80, 60, 1)]
        result = layout(story, frames, fixed_width)
        self.assertEqual([(f["start"], f["end"]) for f in result["frames"]], [(0, 3), (3, 7), (7, 9)])
        self.assertEqual([r["value"] for r in result["frames"][1]["runs"]], ["四五", "六七"])
        self.assertEqual(read_source(store_source(story, frames)), (story, frames))
        story["paragraphs"] = {"0": {"together": True}}
        result = layout(story, [*frames, Frame(20, 120, 90, 1)], fixed_width)
        self.assertEqual([f["end"] for f in result["frames"]], [0, 0, 0, 9])
        self.assertIsNone(result["overflow"])

    def test_color_split_preserves_kerning_and_reuses_only_local_measurements(self):
        story = sample("AV\rAV")
        story["ranges"] = [{"from": 1, "to": 2, "style": "red"}, {"from": 4, "to": 5, "style": "red"}]
        calls = []

        def measure(text, style):
            calls.append(text)
            return 17 if text == "AV" else 10

        result = layout(story, [Frame(1, 3, 17, 2)], measure)
        self.assertEqual([run["x"] for run in result["frames"][0]["runs"]], [1, 8, 1, 8])
        self.assertEqual(calls.count("AV"), 1)
        with self.assertRaises(ValueError):
            layout(story, [Frame(1, 3, 17, 2)], fixed_width)

    def test_skips_frame_too_narrow_for_tab_and_keeps_utf16_overflow(self):
        story = sample("😀\tA\r一二三四")
        story["tabs"] = [[30, "right"]]
        result = layout(story, [Frame(0, 0, 20, 2), Frame(0, 40, 30, 1)], fixed_width)
        self.assertEqual(result["frames"][0]["runs"], [])
        self.assertEqual(result["overflow"], 5)
        self.assertEqual(result["frames"][1]["runs"][-1]["x"], 20)

    def test_invalid_dimensions_and_bad_measures_are_rejected(self):
        for f in [Frame(0, 0, float("nan"), 2), Frame(0, 0, 50, 1.5), Frame(0, 0, 30, True)]:
            with self.subTest(frame=f), self.assertRaises(ValueError):
                layout(sample("abc"), [f], fixed_width)
        with self.assertRaises(ValueError):
            layout(sample("abc"), [Frame(0, 0, 30, 1)], lambda *_: float("inf"))

    def test_source_round_trip_is_independent_of_rendered_layers(self):
        story = sample("A & B <主题> 😀\t12")
        frames = [Frame(5, 9, 210, 4)]
        xml = store_source(story, frames)
        self.assertEqual(read_source(xml), (story, frames))
        with self.assertRaises(ValueError):
            read_source(xml.replace("MyriadPro", "OtherFont"))

    def test_tab_alignment_and_nested_overrides_keep_utf16_offsets(self):
        story = sample("A😀B\t12\tC\tD")
        story.update(tabs=[[85, "right"], [110, "center"], [140, "left"]],
                     ranges=[dict(style="title", **{"from": 0, "to": 4}),
                             dict(style="red", **{"from": 1, "to": 3})])
        result = layout(story, [Frame(10, 30, 160, 3)], fixed_width)
        runs = result["frames"][0]["runs"]
        self.assertEqual([r["x"] for r in runs], [10, 25, 40, 75, 115, 150])
        self.assertEqual(runs[1]["style"]["size"], 15)
        self.assertEqual(runs[1]["style"]["color"], [240, 0, 0])
        self.assertEqual(runs[1]["end"], 3)
        self.assertIsNone(result["overflow"])
        story["ranges"][1]["to"] = 2
        with self.assertRaises(ValueError):
            layout(story, [Frame(0, 0, 160, 2)], fixed_width)

    def test_keep_with_next_and_minimum_lines_do_not_drop_overflow(self):
        story = sample("a\rH\r一二三四五六七八")
        story["paragraphs"] = {"1": {"with_next": True}, "2": {"first": 2, "last": 2}}
        frames = [Frame(0, 0, 20, 3), Frame(50, 0, 20, 4)]
        result = layout(story, frames, fixed_width)
        self.assertEqual([(f["start"], f["end"]) for f in result["frames"]], [(0, 2), (2, 8)])
        self.assertEqual(result["overflow"], 8)
        result = layout(story, frames + [Frame(0, 180, 20, 2)], fixed_width)
        self.assertIsNone(result["overflow"])
        self.assertEqual(result["frames"][-1]["end"], 12)
        self.assertEqual(story["text"], "a\rH\r一二三四五六七八")

    def test_invalid_style_cycles_overlaps_and_tab_collisions(self):
        for patch in ({"styles": {"body": {"parent": "body"}}},
                      {"ranges": [{"from": 0, "to": 2, "style": "red"},
                                  {"from": 1, "to": 3, "style": "title"}]},
                      {"tabs": [[30, "right"]]}):
            with self.subTest(patch=patch), self.assertRaises(ValueError):
                layout({**sample("ABC\tX"), **patch}, [Frame(0, 0, 160, 2)], fixed_width)
