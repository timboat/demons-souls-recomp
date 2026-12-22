"""Tests for which enemy types the randomiser gives a map block (tools/make_random.py, NOTES fix 360): made-up data.

  python3 tools/tests/test_make_random_enemies.py
"""
import os
import random
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import make_random as mr                        # noqa: E402

POOL = ['c2000', 'c2010', 'c2020', 'c2030', 'c3010', 'c3060', 'c3080', 'c3130', 'c3131', 'c3132', 'c3133']


class PickTypes(unittest.TestCase):
    def test_enough_types_and_no_lookalikes(self):
        seen, bears = set(), 0
        for seed in range(400):
            pick = mr.pick_types(POOL, 6, [], random.Random(seed))
            looks = [mr.LOOKS.get(x, x) for x in pick]
            self.assertEqual((len(pick), len(set(looks))), (6, 6))
            bears += 'c3130' in looks
            seen |= set(pick)
        self.assertEqual(seen, set(POOL))
        self.assertTrue(250 < bears < 350, bears)              # 6 of 8 looks: not more likely for having four models

    def test_no_more_new_models_than_allowed(self):
        for seed in range(100):
            pick = mr.pick_types(POOL, 8, ['c2000'], random.Random(seed))
            self.assertLessEqual(len([x for x in pick if x != 'c2000']), mr.NEW_TYPES)

    def test_same_seed_same_types(self):
        self.assertEqual(*[mr.pick_types(POOL, 6, [], random.Random('a')) for _ in range(2)])


if __name__ == '__main__':
    unittest.main()
