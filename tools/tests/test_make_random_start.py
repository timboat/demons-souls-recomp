"""Tests for the randomiser's starting equipment (tools/make_random.py, NOTES fix 336): made-up data only.

  python3 tools/tests/test_make_random_start.py
"""
import os
import random
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import make_random as mr                        # noqa: E402


def weapon(cat, weight, need=(0, 0, 0, 0), magic=0, miracle=0, got=True):
    return {'cat': cat, 'weight': weight, 'need': need, 'magic': magic, 'miracle': miracle, 'got': got}


WEAPONS = {
    1: weapon(1, 2.0, (10, 0, 0, 0)), 2: weapon(4, 2.5, (11, 0, 0, 0)), 3: weapon(1, 0.5, (6, 0, 0, 0)),
    4: weapon(1, 1.0, (30, 0, 0, 0)),                   # too strong
    5: weapon(1, 0.1, got=False),                       # nobody can get it
    6: weapon(1, 30.0),                                 # too heavy
    10: weapon(mr.BOW, 0.6, (12, 10, 0, 0)), 11: weapon(mr.CROSSBOW, 2.5, (10, 0, 0, 0)),
    20: weapon(mr.SHIELD, 1.0, (8, 0, 0, 0)), 21: weapon(mr.SHIELD, 0.7, (6, 0, 0, 0)),
    30: weapon(mr.CATALYST, 0.3, magic=1), 31: weapon(mr.CATALYST, 0.5, magic=1),
    40: weapon(mr.CATALYST, 0.2, miracle=1),
    50: weapon(mr.ARROW, 0.1), 60: weapon(mr.BOLT, 0.1),
}
ARMOUR = {none: (f, 0.0, True, False) for f, _, none in mr.ARMOUR_SLOTS}
for n, (f, _, _) in enumerate(mr.ARMOUR_SLOTS):
    ARMOUR.update({100 + n: (f, 3.0, True, True), 200 + n: (f, 1.0, True, True),
                   300 + n: (f, 0.1, False, True),      # one sex only
                   400 + n: (f, 0.1, True, False)})     # nobody can get it
SPELLS = {1000: (1, -1), 1001: (1, -1), 1002: (1, -1), 1008: (2, -1), 1021: (3, -1),
          2000: (1, 30), 2010: (1, -1), 2011: (1, -1), 2004: (1, -1)}


def old(right, right2=-1, left=-1, armour=(100, 101, 102, 103), spells=(), arrow=-1, arrows=0):
    d = {'equip_Wep_Right': right, 'equip_Subwep_Right': right2, 'equip_Wep_Left': left, 'equip_Subwep_Left': -1,
         'equip_Arrow': arrow, 'arrowNum': arrows, 'equip_Bolt': -1, 'boltNum': 0}
    d.update({a[0]: v for a, v in zip(mr.ARMOUR_SLOTS, armour)})
    d.update({f: spells[i] if i < len(spells) else -1 for i, f in enumerate(mr.SPELL_SLOTS)})
    return d


class Chara:
    def __init__(self, rows):
        self.rows = rows
        self.saved = False

    def get(self, rid, field):
        return self.rows[rid][field]

    def put(self, rid, field, value):
        self.rows[rid][field] = value

    def save(self):
        self.saved = True


def heavy(gear):
    return sum(WEAPONS[gear[f]]['weight'] for f in mr.WEAPON_SLOTS if gear[f] in WEAPONS) + \
        sum(ARMOUR[gear[f]][1] for f, _, _ in mr.ARMOUR_SLOTS)


class Gear(unittest.TestCase):
    def test_every_loadout_keeps_the_rules(self):
        start = old(1, 30, 20)
        where = set()
        for seed in range(400):
            new = dict(start, **mr.class_gear(start, [12, 10, 10, 10], WEAPONS, ARMOUR, random.Random(seed)))
            hands = [new[f] for f in mr.WEAPON_SLOTS[:3]]
            kinds = [mr.roles(WEAPONS[i]) for i in hands]
            self.assertIn({'melee'}, kinds)                                # something to hit with
            self.assertIn(31, hands)                                       # and to cast with
            self.assertFalse({1, 30, 20} & set(hands), hands)              # nothing of its own
            self.assertEqual(new['equip_Subwep_Left'], -1)
            for f, _, none in mr.ARMOUR_SLOTS:
                self.assertTrue(new[f] == none or ARMOUR[new[f]][2] and ARMOUR[new[f]][3], new[f])
            self.assertLessEqual(heavy(new), heavy(start) + 0.001)
            where |= {(n, k) for n, ks in enumerate(kinds) for k in ks}
        self.assertEqual(where, {(n, k) for n in range(3) for k in ('melee', 'ranged', 'shield', 'catalyst')})

    def test_endurance_gives_a_light_class_more_to_choose_from(self):
        start = old(3, 3, 21, armour=(101700, 201700, 301500, 401500))
        for seed in range(50):
            new = dict(start, **mr.class_gear(start, [15, 9, 11, 8], WEAPONS, ARMOUR, random.Random(seed), 12))
            self.assertLessEqual(heavy(new), mr.LOAD_PER_END * 12 + 0.001)
            self.assertTrue(all(new[f] != none for f, _, none in mr.ARMOUR_SLOTS))

    def test_the_right_hand_may_need_both_hands(self):
        w = {**WEAPONS, 7: weapon(1, 1.0, (18, 0, 0, 0))}
        got = [mr.class_gear(old(1, 3, 20), [12, 10, 10, 10], w, ARMOUR, random.Random(s), 20) for s in range(100)]
        self.assertTrue(any(g['equip_Wep_Right'] == 7 for g in got))
        self.assertFalse(any(7 == g['equip_Wep_Left'] for g in got))

    def test_what_others_got_is_less_likely(self):
        def count(used):
            return sum(mr.class_gear(old(1), [12, 10, 10, 10], WEAPONS, ARMOUR, random.Random(s), 20, dict(used))
                       ['equip_Wep_Right'] == 2 for s in range(300))
        self.assertLess(count({2: 2}) * 3, count({}))

    def test_a_class_with_no_armour_stays_light(self):
        start = old(3, 3, 21, armour=(101700, 201700, 301500, 401500))
        new = dict(start, **mr.class_gear(start, [15, 9, 11, 8], WEAPONS, ARMOUR, random.Random(1)))
        self.assertLessEqual(heavy(new), heavy(start) + 0.001)
        self.assertEqual([new[f] for f, _, _ in mr.ARMOUR_SLOTS], [101700, 201700, 301500, 401500])
        start = old(1, 1, 21, armour=(101700, 201700, 301500, 401500))     # some weight to spare: still varied
        seen = set()
        for seed in range(50):
            new = dict(start, **mr.class_gear(start, [15, 9, 11, 8], WEAPONS, ARMOUR, random.Random(seed)))
            self.assertLessEqual(heavy(new), heavy(start) + 0.001)
            seen.add(tuple(sorted(new.items())))
        self.assertGreater(len(seen), 20)

    def test_bow_is_two_handed_and_gets_its_ammunition(self):
        self.assertTrue(mr.usable(WEAPONS[10], (9, 14, 10, 8)))
        self.assertFalse(mr.usable(WEAPONS[10], (7, 14, 10, 8)))
        self.assertFalse(mr.usable(WEAPONS[11], (9, 14, 10, 8)))
        start = old(1, 10, 20, arrow=50, arrows=20)
        kinds = set()
        for seed in range(200):
            rng = random.Random(seed)
            new = dict(start, **mr.class_gear(start, [12, 12, 10, 8], WEAPONS, ARMOUR, rng, 20))
            new.update(mr.class_ammo(start, new, WEAPONS, rng))
            hands = [new[f] for f in mr.WEAPON_SLOTS]
            self.assertNotIn(10, hands)                                    # its own
            kinds.add((11 in hands, new['equip_Arrow'], new['arrowNum'], new['equip_Bolt'], new['boltNum']))
        self.assertEqual(kinds, {(True, -1, 0, 60, 20), (False, -1, 0, -1, 0)})   # no arrows without a bow

    def test_spells(self):
        sorc, mir = set(), set()
        for seed in range(100):
            got = mr.class_spells(old(3, spells=(1001, 1002)), 6, SPELLS, random.Random(seed))
            self.assertEqual(len(got), 2)                       # both slots written, the second perhaps emptied
            sorc.add(tuple(sorted(i for i in got.values() if i > 0)))
            mir.add(tuple(sorted(mr.class_spells(old(3, spells=(2010, 2011)), 13, SPELLS,
                                                 random.Random(seed)).values())))
        self.assertEqual(sorc, {(1008,)})                       # two slots, an attack, not its own
        self.assertEqual(mir, {(2004, 2010), (2004, 2011)})     # its own again: no pair without them

    def test_pool_leaves_out_online_spells_and_fragile_weapons(self):
        class Table:
            def __init__(self, rows):
                self.rows = rows

            def get(self, rid, field):
                return self.rows[rid].get(field, 0)

        tables = {
            'equipparamweapon': Table({100: {'durabilityMax': 10}, 200: {'durabilityMax': 11},
                                       300: {'durabilityMax': 30}, 400: {'durabilityMax': 200}}),
            'equipparamprotector': Table({}),
            'magic': Table({2005: {'slotLength': 1, 'disableOffline': 1}, 2010: {'slotLength': 1}}),
        }
        real = mr.Param, mr.bundle_entry
        mr.Param, mr.bundle_entry = lambda entry, fields: entry, lambda bnd, name: tables[name]
        try:
            weapons, _, spells = mr.gear_tables(
                None, {'EquipParamWeapon': 0, 'EquipParamProtector': 0, 'MagicParam': 0},
                {(0, i) for i in (100, 200, 300, 400)})
        finally:
            mr.Param, mr.bundle_entry = real
        self.assertEqual(sorted(i for i, w in weapons.items() if w['got']), [300, 400])
        self.assertEqual(sorted(spells), [2010])

    def test_random_start_is_seeded_and_changes_only_the_classes(self):
        def run(seed):
            chara = Chara({r: dict(old(1, left=20), baseStr=12, baseDex=10, baseMag=10, baseFai=10, baseEnd=10)
                           for r in (1000, 1001, 3000)})
            mr.random_start(chara, WEAPONS, ARMOUR, SPELLS, seed)
            self.assertTrue(chara.saved)
            return chara.rows
        a, b = run('a'), run('a')
        self.assertEqual(a, b)
        self.assertEqual(a[3000], dict(old(1, left=20), baseStr=12, baseDex=10, baseMag=10, baseFai=10, baseEnd=10))
        self.assertTrue(any(run(s)[1000] != a[1000] for s in ('b', 'c', 'd')))

    def test_spoiler(self):
        lines = mr.start_lines({(0, 1): 'Sword', (mr.SPELL, 1000): 'Soul Arrow'},
                               [(1000, {}, old(1, spells=(1000,), armour=(101700, 201700, 301500, 401500)))])
        self.assertEqual(lines[1:], ['Soldier', '  weapons: Sword (right)', '  armour: none', '  spells: Soul Arrow'])


if __name__ == '__main__':
    unittest.main()
