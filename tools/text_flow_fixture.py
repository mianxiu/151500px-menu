"""Two deterministic input packets for checking native linked-frame edits and undo."""
import json
from tools.text_flow import Frame, layout, read_source, store_source


def fixture(text):
    story = dict(text=text, leading=32, base="body", styles={
        "body": dict(font="ArialMT", size=20, color=[31, 40, 66]),
        "accent": dict(parent="body", color=[167, 50, 34]),
    }, ranges=[{"from": 0, "to": 2, "style": "accent"}])
    frames = [Frame(30, 48, 125, 2), Frame(210, 48, 200, 3)]
    # All line breaks are explicit, so fixture coordinates do not depend on
    # font measurement. Native typography measurement has separate tests.
    packet = layout(story, frames, lambda value, style: len(value) * style["size"])
    assert packet["overflow"] is None
    packet["source"] = store_source(story, frames)
    assert read_source(packet["source"]) == (story, frames)
    return packet


if __name__ == "__main__":
    before = fixture("AV\rTwo\rThree")
    after = fixture("AV\rOne\rTwo\rThree")
    assert before["frames"][0]["runs"][-1]["value"] == after["frames"][1]["runs"][0]["value"] == "Two"
    print(json.dumps({"before": before, "after": after}, ensure_ascii=True, separators=(",", ":")))
