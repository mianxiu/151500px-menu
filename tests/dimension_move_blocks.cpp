// g++ -std=c++17 -Inative tests/dimension_move_blocks.cpp -o dimension_move_blocks.exe
#include <cassert>
#include "vendor/json/json.hpp"
using Json = nlohmann::json;
#include "DimensionMath.h"

using namespace DimensionMath;

static void testSelectedHandles() {
    // Zoomed 10.7 mm label: its text rectangle contains the angle diamond.
    const Vec2 p1{349,212}, p2{1193,210}, angle{790,718};
    for (double scale : {1., 1.25, 1.5, 2.}) {
        auto hit = [&](Vec2 at, bool label=true, bool pencil=false) {
            return selectedHitPart(at, p1, p2, angle, scale, pencil, label);
        };
        assert(hit(angle) == 4);
        assert(hit(angle + Vec2{12*scale,0}) == 4);
        assert(hit(angle + Vec2{14*scale,0}) == 5);
        assert(hit(p1) == 1 && hit(p2) == 2);
        assert(hit(p2 + Vec2{0,-10*scale}) == 2);
        assert(hit({417,735}, false, true) == 6);
        assert(hit({600,400}, false) == 0);
    }
    // A short line at low magnification can fit all three hit areas in 20 px.
    assert(selectedHitPart(Vec2{4,0}, Vec2{0,0}, Vec2{20,0}, Vec2{10,0}, 1., false, true) == 1);
    assert(selectedHitPart(Vec2{16,0}, Vec2{0,0}, Vec2{20,0}, Vec2{10,0}, 1., false, true) == 2);
    assert(selectedHitPart(Vec2{9,0}, Vec2{0,0}, Vec2{20,0}, Vec2{10,0}, 1., false, true) == 4);
}

int main() {
    testSelectedHandles();
    DocumentModel doc;
    doc.rigs.clear();
    for (int i = 0; i < 512; ++i) {
        Item it;
        it.id = i + 1;
        it.rigId = 0;
        it.p1 = {double(i), 15};
        it.p2 = {double(i + 50), 15};
        doc.items.push_back(it);
    }
    const auto last = doc.moveBlock(511, false);
    for (int i = 0; i < 100; ++i) assert(doc.translateBlock(last, {1, -2}));
    assert(doc.items.back().p1.x == 611 && doc.items.back().p2.y == -185);
    for (int i = 0; i < 511; ++i)
        assert(doc.items[i].p1.x == i && doc.items[i].p2.y == 15);
    assert(doc.translateBlock(doc.moveBlock(0, false), {10, 15}));
    assert(doc.items.front().p1.x == 10 && doc.items.back().p1.x == 611);
    assert(!doc.translateBlock({0, 512}, {12, 0}));

    doc.rigs.resize(2);
    doc.rigs[0].id = doc.activeRigId = 1;
    doc.rigs[1].id = 2;
    doc.items[1].rigId = 1;
    doc.items[2].rigId = doc.items[4].rigId = 2;
    doc.perspective = doc.perspectiveFrame();
    assert(doc.perspective.enabled);
    const auto before = doc;
    const auto second = doc.moveBlock(2, false);
    assert(doc.moveBlock(2, true).rigId == 1);
    assert(doc.translateBlock(second, {8, -6}));
    assert(doc.items[2].p1.x == 10 && doc.items[4].p2.y == 9);
    assert(doc.rigs[1].origin.x == before.rigs[1].origin.x + 8);
    assert(doc.rigs[0].origin.x == before.rigs[0].origin.x);
    assert(doc.items[1].p1.x == 1 && doc.items[3].p1.x == 3);
    assert(doc.perspective.origin.x == before.perspective.origin.x);
    assert(doc.perspective.corners[0].y == before.perspective.corners[0].y);
    doc.items[4].p2.x = 999999;
    assert(!doc.translateBlock(second, {5, 0}));
    assert(doc.items[2].p1.x == 10 && doc.rigs[1].origin.x == before.rigs[1].origin.x + 8);
    assert(!doc.translateBlock({7}, {1, 0}));
}
