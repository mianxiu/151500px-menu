from types import SimpleNamespace
import unittest

from backend.uxp_bridge import gradient_view_candidate


class GradientViewTests(unittest.TestCase):
    def test_photoshop_2022_fitted_ellipse_checks_both_physical_extents(self):
        hb=dict(photoshop_version='23.3.1',probe_version='0.3.279',legacy_preview_available=True,
                document_redraw_available=False,native_gradient_view_available=True)
        matrix=[2.1996672212978368,0,0,2.1988600379987333,-406.21963394342765,-133.03103229892338]
        view=dict(document=[1983,1736],matrix=matrix)
        def accepts(env):
            return gradient_view_candidate(env,SimpleNamespace(gradient_overlay=True,gradient_view=view),
                                           {'fill':{'kind':'gradient'}})
        self.assertTrue(accepts(hb))
        self.assertFalse(accepts({**hb,'probe_version':'0.3.278'}))
        matrix[3]+=0.0001
        self.assertFalse(accepts(hb))

    def test_large_canvas_needs_physical_pixels_and_new_executor(self):
        def accepts(doc, axes, version='0.3.252'):
            heartbeat=dict(photoshop_version='24.0.1',probe_version=version,
                           document_redraw_available=False,legacy_preview_available=True)
            view=dict(document=doc,matrix=axes+[0,0])
            return gradient_view_candidate(heartbeat,SimpleNamespace(gradient_overlay=True,gradient_view=view),
                                           {'fill':{'kind':'gradient'}})
        doc=[2501,1801]
        x,y=2*doc[0]/1668,2*doc[1]/1201
        self.assertTrue(accepts(doc,[x,0,0,y]))
        self.assertTrue(accepts(doc,[0,-y,x,0]))
        self.assertFalse(accepts(doc,[x,0,0,y],'0.3.251'))
        self.assertFalse(accepts(doc,[3,0,0,3]))
        self.assertFalse(accepts(doc,[x,.01,0,y]))
        self.assertFalse(accepts([2561,1600],[2,0,0,2]))
        self.assertFalse(accepts([2560,1921],[2,0,0,2]))

    def test_rotated_coprime_fit_requires_physical_pixel_extents_and_new_executor(self):
        hb=dict(photoshop_version='24.0.1',probe_version='0.3.237',
                document_redraw_available=False,legacy_preview_available=True)
        def accepts(matrix):
            view=dict(document=[601,449],matrix=matrix+[0,0])
            return gradient_view_candidate(hb,SimpleNamespace(gradient_overlay=True,gradient_view=view),
                                           {'fill':{'kind':'gradient'}})
        a,b,c,d=.5380205953707365,-.59741561509287,.5974707949695722,.5379709060631324
        self.assertTrue(accepts([a,b,c,d]))
        for bad in ([a,b,c+.001,d],[a,-b,c,-d],[a*1.0001,b,c*1.0001,d],[0,1,-1.2,0]):
            self.assertFalse(accepts(bad))
        hb['probe_version']='0.3.236'
        self.assertFalse(accepts([a,b,c,d]))

    def test_rotation_reentry_needs_new_executor_and_matching_axes(self):
        hb=dict(photoshop_version='24.0.1', probe_version='0.3.232',
                document_redraw_available=False, legacy_preview_available=True)
        def accepts(m):
            preview=SimpleNamespace(gradient_overlay=True,gradient_view=dict(document=[600,450],matrix=m+[1,-3]))
            return gradient_view_candidate(hb,preview,{'fill':{'kind':'gradient'}})
        for m in ([0,1,-1,0],[.3,-.4,.4,.3],[-1.2,1.6,-1.6,-1.2],[-.5,0,0,-.5]):
            self.assertTrue(accepts(m))
        for m in ([0,1,1,0],[0,1,-2,0],[0,3,-3,0],[.3,.4,-.4,.31],[0,float('nan'),1,0]):
            self.assertFalse(accepts(m))
        hb['probe_version']='0.3.229'
        self.assertFalse(accepts([0,1,-1,0]))

    def test_photoshop_2022_requires_both_preview_protocols(self):
        preview = SimpleNamespace(gradient_overlay=True, gradient_view=dict(
            matrix=[1, 0, 0, 1, 30, 15], document=[1300, 800]))
        hb = dict(photoshop_version='23.3.1', probe_version='0.3.275',
                  document_redraw_available=False, legacy_preview_available=True)
        def allowed(**changes):
            return gradient_view_candidate({**hb, **changes}, preview, {'fill': {'kind': 'gradient'}})
        self.assertTrue(allowed())
        self.assertTrue(allowed(photoshop_version='23.5.5'))
        for host in ('23.2.9', '24.0.0', '24.1.0', '23.x', None):
            self.assertTrue(allowed(photoshop_version=host))
        self.assertFalse(allowed(probe_version='0.3.274'))
        self.assertFalse(allowed(legacy_preview_available=False))
        self.assertFalse(allowed(document_redraw_available=None))
        self.assertFalse(allowed(document_redraw_available=True))

    def test_host_and_target_fences(self):
        heartbeat = dict(photoshop_version='24.0.1', probe_version='0.3.220',
                         document_redraw_available=False, legacy_preview_available=True)
        view = dict(matrix=[2, 0, 0, 2, -50, 25], document=[600, 450])
        preview = SimpleNamespace(gradient_overlay=True, gradient_view=view)
        paint = {'fill': {'kind': 'gradient'}}
        self.assertTrue(gradient_view_candidate(heartbeat, preview, paint))
        for change in [dict(probe_version='0.3.219'),
                       dict(legacy_preview_available=False), dict(document_redraw_available=True)]:
            self.assertFalse(gradient_view_candidate({**heartbeat, **change}, preview, paint))
        for bad in [dict(mask_batch=True, **paint), {'fill': {'kind': 'solid'}}]:
            self.assertFalse(gradient_view_candidate(heartbeat, preview, bad))
        for invalid in [None, {}, dict(view, matrix=[0, 1, -1, 0, 0, 0]),
                        dict(view, matrix=[1, 0, 0, 2, 0, 0]), dict(view, document=[4096, 4096])]:
            preview.gradient_view = invalid
            self.assertFalse(gradient_view_candidate(heartbeat, preview, paint))
        preview.gradient_view = view
        preview.gradient_overlay = False
        self.assertFalse(gradient_view_candidate(heartbeat, preview, paint))

    def test_executor_308_extended_envelope_supports_large_canvas_zoom_and_degraded_view(self):
        hb = dict(photoshop_version='23.3.1', probe_version='0.3.308',
                  document_redraw_available=False, legacy_preview_available=True,
                  native_gradient_view_available=True)
        paint = {'fill': {'kind': 'gradient'}}
        # 3200x2000 at ~33.3% fit-to-screen zoom (rejected by < 0.3.308)
        big_view = dict(document=[3200, 2000],
                        matrix=[2.999062792877226, 0, 0, 2.998500749625187, -701.78, -386.8])
        self.assertTrue(gradient_view_candidate(hb, SimpleNamespace(gradient_overlay=True, gradient_view=big_view), paint))
        self.assertFalse(gradient_view_candidate({**hb, 'probe_version': '0.3.307'},
                                                 SimpleNamespace(gradient_overlay=True, gradient_view=big_view), paint))
        # Degraded panel-only mode (gradient_view=None) still allows UXP pulse preview on >= 0.3.308
        self.assertTrue(gradient_view_candidate(hb, SimpleNamespace(gradient_overlay=True, gradient_view=None), paint))
        # Invalid/singular/inverted matrices are still rejected
        for bad_matrix in ([0, 1, 1, 0, 0, 0], [0, 0, 0, 0, 0, 0], [1, float('nan'), 0, 1, 0, 0]):
            self.assertFalse(gradient_view_candidate(
                hb, SimpleNamespace(gradient_overlay=True, gradient_view=dict(document=[3200, 2000], matrix=bad_matrix)), paint))
