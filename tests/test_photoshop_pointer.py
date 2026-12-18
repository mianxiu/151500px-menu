import unittest

from tools.photoshop_pointer import absolute, crossing, move_to


LEFT = (-3840, 0, 0, 2160)
MAIN = (0, 0, 3840, 2160)
RIGHT = (3840, -16, 7680, 2144)
DESKTOP = (-3840, -16, 7680, 2160)


class PointerTest(unittest.TestCase):
    def test_virtual_desktop_roundtrip(self):
        for x in (-3840, -1, 0, 3839, 3840, 4470, 7679):
            self.assertEqual(absolute(x, -3840, 11520) * 11520 // 65536 - 3840, x)
        with self.assertRaises(ValueError):
            absolute(7680, -3840, 11520)

    def test_only_shared_edges(self):
        self.assertEqual(crossing(LEFT, MAIN, (431, 563)), [(-8, 563), (2, 563)])
        self.assertEqual(crossing(RIGHT, MAIN, (431, 563)), [(3847, 563), (3837, 563)])
        self.assertEqual(crossing(MAIN, (0, 2160, 3840, 4320), (61, 2300)),
                         [(61, 2152), (61, 2162)])
        for src, pt in ((LEFT, (4470, 608)), (MAIN, (3888, -8))):
            with self.assertRaises(ValueError):
                crossing(src, RIGHT, pt)

    def test_recheck_landing_and_stop_on_displacement(self):
        for landing in ((4470, 608), (3839, 608), (4471, 608), None):
            positions = [(3000, 608), (3832, 608), (3840, 600), landing]
            events = []
            options = dict(foreground=lambda: True, allowed=lambda p: landing or p[0] != 3842,
                           mouse=lambda: positions[len(events)], desktop=DESKTOP,
                           monitor=lambda p: RIGHT if p[0] >= 3840 else MAIN,
                           send=lambda x, y: events.append((x, y)), pause=lambda: None,
                           clip=lambda: RIGHT if len(events) == 2 else DESKTOP)
            if landing == (4470, 608):
                move_to(landing, **options)
            else:
                with self.assertRaises(RuntimeError):
                    move_to((4470, 608), **options)
            self.assertEqual(len(events), 3 if landing else 0)

    def test_warp_before_first_sample(self):
        target = (4470, 608)
        for bounce in ((3839, 608), (3840, 600), (3822, 608)):
            events = []
            positions = [target, bounce, (3832, 608), (3840, 600), target]
            clips = [DESKTOP, MAIN, DESKTOP, RIGHT, DESKTOP]
            if bounce[0] == 3840:
                positions, clips = [target, bounce, (3842, 608), target], [DESKTOP, RIGHT, DESKTOP, DESKTOP]
            options = dict(foreground=lambda: True, allowed=lambda p: True,
                           mouse=lambda: positions[len(events)], desktop=DESKTOP,
                           monitor=lambda p: RIGHT if p[0] >= 3840 else MAIN,
                           send=lambda x, y: events.append((x, y)), pause=lambda: None,
                           clip=lambda: clips[len(events)])
            if bounce[0] in (3839, 3840):
                move_to(target, **options)
                self.assertEqual(len(events), len(positions) - 1)
            else:
                with self.assertRaises(RuntimeError):
                    move_to(target, **options)
                self.assertEqual(len(events), 1)
