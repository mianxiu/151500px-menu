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
