"""Tests for meshcode.py (standard library only).

python -I tools/geodata/test_meshcode.py
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from meshcode import (cell, locator, mesh1_code, mesh2_code, mesh3_code,  # noqa: E402
                      mesh3_of, mesh3_of_cell, mesh3_rowcol)


class MeshTest(unittest.TestCase):
    def test_tokyo_station(self):
        # 35.681236 N, 139.767125 E
        # lat*1.5 = 53.52 -> p 53; lon-100 = 39.77 -> u 39
        # (53.52-53)*8 = 4.15 -> q 4; 0.767*8 = 6.14 -> v 6
        # (4.15-4)*10 = 1.4 -> r 1; (6.137-6)*10 = 1.4 -> w 1
        self.assertEqual(mesh1_code(35.681236, 139.767125), 5339)
        self.assertEqual(mesh2_code(35.681236, 139.767125), 533946)
        self.assertEqual(mesh3_of(35.681236, 139.767125), 53394611)

    def test_mesh_corner(self):
        # the SW corner of a mesh belongs to that mesh
        self.assertEqual(mesh3_of(35 + 20 / 60, 139), 53390000)
        # just south of the 1st-mesh edge, on the west edge of 1st mesh 39
        self.assertEqual(mesh3_of("35.333333", 139), 52397090)

    def test_rowcol_roundtrip(self):
        for code in (53394611, 36221234, 68414567, 30366789):
            a, b = mesh3_rowcol(code)
            self.assertEqual(mesh3_code(a, b), code)

    def test_cell(self):
        Y, X = cell(35.681236, 139.767125, 5)
        code, (sy, sx) = mesh3_of_cell(Y, X, 5)
        self.assertEqual(code, 53394611)
        self.assertTrue(0 <= sy < 32 and 0 <= sx < 32)

    def test_locator(self):
        self.assertEqual(locator(35.681236, 139.767125), "PM95vq")
        # FN31pr is the usual example (Newington, CT: 41.714775 N, 72.727260 W)
        self.assertEqual(locator(41.714775, -72.727260), "FN31pr")
        self.assertEqual(locator(-34.91, -56.21166), "GF15vc")


if __name__ == "__main__":
    unittest.main()
