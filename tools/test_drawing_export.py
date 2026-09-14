#!/usr/bin/env python3
"""Headless visibility, topology and export tests; requires numpy + pycairo."""
import importlib.util
from pathlib import Path
import unittest
import numpy as np

spec = importlib.util.spec_from_file_location("drawing_export", Path(__file__).with_name("drawing_export.py"))
drawing = importlib.util.module_from_spec(spec)
spec.loader.exec_module(drawing)


class DrawingTests(unittest.TestCase):
    def test_continuous_occlusion_boundary(self):
        # This foreground triangle covers x=[2,8] at y=0. Clip precisely, not samples.
        triangles = np.array([[[2.,0.,1.],[8.,0.,1.],[5.,3.,1.]]])
        result = drawing.visible_intervals(np.array([0.,0.,0.]), np.array([10.,0.,0.]), triangles, 1e-8)
        self.assertEqual(len(result), 2)
        np.testing.assert_allclose(result, [[0,.2],[.8,1]], atol=1e-7)

    def test_background_and_own_surface_do_not_occlude(self):
        triangles = np.array([[[2.,-1.,0.],[8.,-1.,0.],[5.,3.,0.]]])
        self.assertEqual(drawing.visible_intervals(np.array([0.,0.,0.]), np.array([10.,0.,0.]), triangles, 1e-8), [(0.,1.)])

    def test_overlap_union(self):
        triangles = np.array([[[1.,0.,1.],[6.,0.,1.],[3.,3.,1.]], [[4.,0.,2.],[9.,0.,2.],[6.,3.,2.]]])
        result = drawing.visible_intervals(np.array([0.,0.,0.]), np.array([10.,0.,0.]), triangles, 1e-8)
        np.testing.assert_allclose(result, [[0,.1],[.9,1]], atol=1e-7)

    def test_depth_crossing(self):
        triangles = np.array([[[0.,-1.,0.],[10.,-1.,10.],[5.,5.,5.]]])
        result = drawing.visible_intervals(np.array([0.,0.,5.]), np.array([10.,0.,5.]), triangles, 1e-8)
        self.assertTrue(any(abs(hi-.5) < 1e-7 for lo, hi in result))

    def test_join_retains_geometry(self):
        result = drawing.join_segments([(np.array([0,0]),np.array([1,0]),.35),
                                        (np.array([1,0]),np.array([1,1]),.35)], 1e-8)
        self.assertEqual(len(result), 1)
        self.assertEqual(len(result[0][0]), 3)

    def test_dimension_line_is_continuous(self):
        sheet = drawing.Sheet()
        drawing.horizontal_dimension(sheet, 10, 110, 30, 50, '100 mm')
        self.assertIn(('line', [[10.,50.],[110.,50.]], .1), sheet.items)
        text = [item for item in sheet.items if item[0] == 'text'][0]
        self.assertGreater(text[2], 50)


if __name__ == "__main__":
    unittest.main()
