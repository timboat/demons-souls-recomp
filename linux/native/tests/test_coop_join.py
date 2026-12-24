"""What the Tk launcher's Join box refuses (launcher.py coop_problem), the same answers as the Windows and Mac launcher
gives (mac/launcher/src-tauri/src/coop.rs, test codes). No window."""
import os, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import launcher


class Join(unittest.TestCase):
    def why(self, typed, mode='join', game='game'):
        return launcher.coop_problem({'coop': mode, 'game': game, 'coop_join': typed})

    def test_goes_through(self):
        for t in ('acorn-actor-adult-album', 'ACORN actor adult album', 'aco-act-adu-alb', '1.2.3.4', 'host.example:36100',
                  'my-pc.example.com', 'big-red-gaming-pc', 'acorn', 'acorn-pc', 'fox-den', 'acorn-actor-pc', 'ac-act-adu',
                  'acorns-actor-adult'):
            self.assertIsNone(self.why(t), t)

    def test_refused(self):
        for part, typed in (("needs the host's join code", ('', '  ')),
                            ('without commas', ('a, b', '1.2.3.4;5.6.7.8')),
                            ('check the spelling', ('acorn-actor-adult-albun', 'acorn zzz adult qqq')),
                            ('without spaces', ('1.2.3.4 5.6.7.8',)),
                            ('has four words', ('acorn-actor-adult', 'Acorn_Actor', 'acorn actor', 'acorn-actor-adult-album-acorn',
                                                'aco-ACT-adul', 'aco-act-adu-alb-ali'))):
            for t in typed:
                self.assertIn(part, self.why(t) or '', t)

    def test_only_for_join(self):
        self.assertIsNone(self.why('', mode='host'))
        self.assertIsNone(self.why('', mode='off'))
        self.assertIsNone(self.why('', game='bossrush'))


if __name__ == '__main__':
    unittest.main()
