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

POOR_LOG = LOG.rsplit("[OMWSE_TEST] phase=mode old=Dialogue new=Travel", 1)[0].replace(
    "gold=1000", "gold=0") + "[OMWSE_TEST] phase=done\nQuitting peacefully"
POOR_TRACE = TRACE.partition("trial cancel price=")[0] + "trial disabled price=15\nshutdown"


class Trial(unittest.TestCase):
    def test_complete(self):
        self.assertEqual(verify(LOG, TRACE), 15)
        fading = LOG.replace("[OMWSE_TEST] phase=arrival", (
            "[OMWSE_TEST] phase=mode old=Travel new=Dialogue arg=none\n"
            "[OMWSE_TEST] phase=mode old=Dialogue new=none arg=none\n"
            "[OMWSE_TEST] phase=arrival"))
        self.assertEqual(verify(fading, TRACE), 15)

    def test_poor_requires_a_positive_dynamic_fare(self):
        for price in (1, 15, 1234):
            trace = POOR_TRACE.replace("price=15", f"price={price}")
            self.assertEqual(verify(POOR_LOG, trace, poor=True), price)
        for price in ("0", "-1", "1.5", "15 extra", "", "+15"):
            with self.subTest(price=price), self.assertRaises(ValueError):
                verify(POOR_LOG, POOR_TRACE.replace("price=15", f"price={price}"), poor=True)

    def test_poor_must_end_in_same_dialogue_without_movement_or_payment(self):
        for before, after in [
                ("initial=0", "initial=1"), ("gold=0", "gold=1000"),
                ("arg=same", "arg=other"), ("arg=none", "arg=other"),
                ("phase=cancel", "phase=cancel paid=15"),
                ("cancel cell=Seyda_Neen", "cancel cell=Balmora"),
                ("cancel cell=Seyda_Neen grid=-2,-9 gold=0", "cancel cell=Seyda_Neen grid=-2,-9 gold=1"),
                ("same=1 bridge=1\n[OMWSE_TEST] phase=done", "same=0 bridge=1\n[OMWSE_TEST] phase=done"),
                ("bridge=1\n[OMWSE_TEST] phase=done", "bridge=0\n[OMWSE_TEST] phase=done"),
                ("x=10 y=20 z=5 same=1 bridge=0", "x=10 y=20 z=10 same=1 bridge=0"),
                ("phase=done", "phase=mode old=Dialogue new=Travel arg=same\n[OMWSE_TEST] phase=done"),
                ("phase=done", "phase=arrival cell=Balmora\n[OMWSE_TEST] phase=done"),
                ("phase=done", "phase=travel2\n[OMWSE_TEST] phase=done")]:
            with self.subTest(after=after):
                self.assertIn(before, POOR_LOG)
                with self.assertRaises(ValueError):
                    verify(POOR_LOG.replace(before, after, 1), POOR_TRACE, poor=True)

    def test_poor_rejects_retries_and_false_native_confirmation(self):
        for before, after in [
                ("trial disabled", "trial cancel"), ("trial disabled", "trial confirm"),
                ("trial disabled", "trial send\nsent ask\nreply ask\ndispatch travel\ntrial disabled"),
                ("dialogue options=5", "dialogue options=0"), ("trial edited", "trial skipped"),
                ("shutdown", "dispatch travel\nshutdown"), ("shutdown", "trial confirm price=15"),
                ("dispatch travel", "dispatch barter")]:
            with self.subTest(after=after), self.assertRaises(ValueError):
                verify(POOR_LOG, POOR_TRACE.replace(before, after), poor=True)

    def test_no_missing_or_duplicate_evidence_or_mixed_runs(self):
        for engine, plugin, poor in [(LOG, TRACE, False), (POOR_LOG, POOR_TRACE, True)]:
            with self.assertRaises(ValueError):
                verify(engine, plugin, poor=not poor)
            for stream, text in enumerate((engine, plugin)):
                lines = text.splitlines()
                for i, line in enumerate(lines):
                    # The plugin may log the current list more than once.
                    if line.startswith("dialogue options="):
                        continue
                    for count in ((0,) if line == "Quitting peacefully" else (0, 2)):
                        with self.subTest(poor=poor, line=i, stream=stream, count=count):
                            pair = [engine, plugin]
                            pair[stream] = "\n".join(lines[:i] + [line]*count + lines[i+1:])
                            with self.assertRaises(ValueError):
                                verify(*pair, poor=poor)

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
