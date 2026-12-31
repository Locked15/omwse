"""Synthetic traces. A passed unit test is not a game result."""
import unittest
from check_native_trial import verify


START = 'cell=Seyda_Neen grid=-2,-9 gold=1000 x=10 y=20 z=5'
SCENE = f"""start
route npc=darvame_hleran destination=Balmora grid=-3,-3 initial=0 x=-21000 y=-18000 z=70
activate {START} range=80
mode old=none new=Dialogue arg=same
dialogue {START} same=1 bridge=1
mode old=Dialogue new=Travel arg=same
travel1 {START} same=1 bridge=0
mode old=Travel new=Dialogue arg=none
cancel {START} same=1 bridge=1
mode old=Dialogue new=Travel arg=same
travel2 {START} same=1 bridge=0
arrival cell=Balmora grid=-3,-3 gold=985 x=-21001 y=-18000 z=25 paid=15
done"""
LOG = ''.join(f"[OMWSE_TEST] phase={line}\n" for line in SCENE.splitlines()) + 'Quitting peacefully'
TRACE = """initialized
trial armed
field_attached
dialogue options=5
sent preview
reply preview
trial hover_verified
draft_inserted
trial edited
trial send
sent ask
reply ask
dispatch travel
trial cancel price=15
dialogue options=5
trial send
sent ask
reply ask
dispatch travel
trial confirm price=15
shutdown"""


class Trial(unittest.TestCase):
    def test_complete(self):
        self.assertEqual(verify(LOG, TRACE), 15)

    def test_observer_must_confirm(self):
        for before, after in [
                ('arg=same', 'arg=other'), ('bridge=1', 'bridge=0'), ('gold=985', 'gold=984'),
                ('x=-21001', 'x=-50000'), ('x=-21001', 'x=nan'), ('gold=1000', 'gold=999'),
                ('phase=cancel', 'phase=skip'), ('cell=Balmora', 'cell=Seyda_Neen'),
                ('phase=done', 'phase=timeout'), ('Quitting peacefully', '')]:
            with self.subTest(before=before), self.assertRaises(ValueError):
                verify(LOG.replace(before, after, 1), TRACE)

    def test_native_trace_must_match(self):
        for before, after in [
                ('confirm price=15', 'confirm price=14'), ('cancel price=15', 'cancel price=16'),
                ('draft_inserted', 'dispatch travel'), ('trial edited', ''),
                ('dispatch travel', 'dispatch travel\ndispatch travel'), ('trial send', '')]:
            with self.subTest(before=before), self.assertRaises(ValueError):
                verify(LOG, TRACE.replace(before, after, 1))


if __name__ == '__main__':
    unittest.main()
