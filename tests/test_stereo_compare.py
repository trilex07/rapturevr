"""Image evidence heuristics: independent eye targets, flat views, and parallax."""
import contextlib
import importlib.util
import io
from pathlib import Path
import random
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    'stereo_compare', Path(__file__).resolve().parents[1] / 'tools/stereo_compare.py')
compare = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compare)


class StereoCompareTests(unittest.TestCase):
    def test_duplicate_views_do_not_prove_stereo(self):
        rng = random.Random(1)
        rows = [[rng.randrange(256) for _ in range(256)] for _ in range(60)]
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            compare.compare_views(rows, rows)
        self.assertIn('no measurable parallax', output.getvalue())

    def test_depth_dependent_shift(self):
        rng = random.Random(2)
        left = [[rng.randrange(256) for _ in range(256)] for _ in range(60)]
        right = []
        for y, row in enumerate(left):
            shift = 4 * (1 + y // 10)
            right.append([0] * shift + row[:-shift])
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            compare.compare_views(left, right)
        self.assertIn('depth-dependent parallax', output.getvalue())

    def test_pair_dimension_mismatch(self):
        with patch.object(compare, 'load', side_effect=[(8, 6, []), (9, 6, [])]):
            with self.assertRaisesRegex(SystemExit, 'dimensions differ'):
                compare.analyse_pair('left', 'right')

    def test_flat_pair_has_no_verdict(self):
        pixels = [[0] * 8 for _ in range(6)]
        output = io.StringIO()
        with patch.object(compare, 'load', return_value=(8, 6, pixels)):
            with contextlib.redirect_stdout(output):
                compare.analyse_pair('left', 'right')
        self.assertIn('FLAT view', output.getvalue())
        self.assertNotIn('depth-dependent parallax', output.getvalue())


if __name__ == '__main__':
    unittest.main()
