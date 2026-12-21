"""Tests for the randomiser's enemy AI scripts (tools/make_random.py, NOTES fix 335): made-up data only.

  python3 tools/tests/test_make_random_ai.py
"""
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)
import make_random as mr                        # noqa: E402
import souls_formats as sf                      # noqa: E402
from test_make_item_catalog import bnd3, dcx    # noqa: E402


class Think:
    """NpcThinkParam as ai_needs reads it."""

    def __init__(self, rows):
        self.rows = rows

    def get(self, rid, field):
        return self.rows[rid][field]


def bundle(scripts):
    b = sf.Bnd3(bnd3({1000 + i: s.encode() for i, s in enumerate(scripts.values())}))
    for e, name in zip(b.entries, scripts):
        e['name'] = 'N:\\x\\' + name
    return dcx(b.write())


def read(data):
    return {mr.script_name(e): e for e in sf.Bnd3(sf.dcx_decompress(data)[0]).entries}


OWN = {'goal_list.lua': 'GOAL_A = 1', '100000_battle.lua': 'REGISTER_GOAL(GOAL_A, "a")',
       '100000_logic.lua': 'function A_Logic(ai) end'}
OTHER = {'200000_battle.lua': 'REGISTER_GOAL(GOAL_B, "b")\nfunction B_Activate(ai) Shared(ai) end',
         '200000_logic.lua': 'function B_Logic(ai) end -- Unused(ai)',
         '300000_battle.lua': 'function Shared(ai) end', '400000_battle.lua': 'function Unused(ai) end'}
THINK = Think({1: {'battleGoalID': 100000, 'logicId': 100000}, 2: {'battleGoalID': 200000, 'logicId': 200000}})


class Ai(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.usr = self.tmp.name
        os.makedirs(os.path.join(self.usr, 'SCRIPT'))
        for world, scripts in (('m02', OWN), ('m03', OTHER)):
            with open(os.path.join(self.usr, 'SCRIPT', world + '.luabnd.dcx'), 'wb') as f:
                f.write(bundle(scripts))

    def tearDown(self):
        self.tmp.cleanup()

    def test_needs(self):
        self.assertEqual(mr.ai_needs(THINK, {2, 99}), {'200000_battle.lua', '200000_logic.lua'})

    def test_enemy_from_another_world_brings_its_scripts(self):
        out, added = mr.ai_bundles(self.usr, THINK, {'m02': {1, 2}})
        got = read(out['m02'])
        self.assertEqual(added, 3)      # its two and the one they use; not the one only a comment names
        self.assertEqual(set(got), set(OWN) | {'200000_battle.lua', '200000_logic.lua', '300000_battle.lua'})
        self.assertEqual(got['200000_logic.lua']['data'].decode(), OTHER['200000_logic.lua'])
        self.assertEqual(got['100000_battle.lua']['data'].decode(), OWN['100000_battle.lua'])
        ids = [e['id'] for e in got.values()]
        self.assertEqual(len(ids), len(set(ids)))

    def test_a_world_with_all_its_scripts_is_left_alone(self):
        self.assertEqual(mr.ai_bundles(self.usr, THINK, {'m02': {1}, 'm03': {2}}), ({}, 0))


if __name__ == '__main__':
    unittest.main()
