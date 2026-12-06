import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import liveness as lv  # noqa: E402

D = lv.DOWN_S
TICK = 0.05


class TestLiveness(unittest.TestCase):
    def setUp(self):
        self.w = lv.Liveness()

    def run_frozen(self, hb, t0, t1):
        """Feeds hb unchanged from t0 to t1 at 20 Hz; returns all events."""
        evs = []
        t = t0
        while t <= t1 + 1e-9:
            e, _ = self.w.update(hb, t)
            evs += e
            t += TICK
        return evs

    def test_starts_ctld_down(self):
        self.assertEqual(self.w.state, lv.CTLD_DOWN)

    def test_first_reading_is_checking(self):
        self.assertEqual(self.w.update(100, 0.0), ([], 0.0))
        self.assertEqual(self.w.state, lv.CHECKING)

    def test_steady_advance_stays_up(self):
        hb = 0
        for i in range(200):
            hb += 100
            evs, _ = self.w.update(hb, i * TICK)
            self.assertEqual(evs, [])
        self.assertEqual(self.w.state, lv.UP)

    def test_down_once_at_threshold(self):
        self.w.update(1, 0.0)
        self.w.update(2, 1.0)
        self.assertEqual(self.w.update(2, 1.0 + D - 0.001), ([], 0.0))
        self.assertEqual(self.w.state, lv.UP)
        evs, age = self.w.update(2, 1.0 + D)
        self.assertEqual(evs, [lv.EV_DOWN])
        self.assertAlmostEqual(age, D)
        self.assertEqual(self.w.state, lv.DOWN)
        # staying frozen: no repeat
        self.assertEqual(self.run_frozen(2, 1.0 + D + TICK, 30.0), [])
        self.assertEqual(self.w.state, lv.DOWN)

    def test_back_on_next_change(self):
        self.w.update(1, 0.0)
        self.w.update(2, 1.0)
        self.run_frozen(2, 1.0, 5.0)
        evs, age = self.w.update(3, 6.0)
        self.assertEqual(evs, [lv.EV_BACK])
        self.assertAlmostEqual(age, 5.0)
        self.assertEqual(self.w.state, lv.UP)
        # a second outage gives a second DOWN
        evs, _ = self.w.update(3, 6.0 + D)
        self.assertEqual(evs, [lv.EV_DOWN])

    def test_backwards_is_restart(self):
        self.w.update(5000, 0.0)
        self.w.update(6000, TICK)
        evs, _ = self.w.update(10, 2 * TICK)      # faster than DOWN_S
        self.assertEqual(evs, [lv.EV_RESTARTED])
        self.assertEqual(self.w.state, lv.UP)

    def test_restart_after_down(self):
        self.w.update(5000, 0.0)
        self.w.update(6000, TICK)
        self.run_frozen(6000, TICK, 3.0)
        self.assertEqual(self.w.state, lv.DOWN)
        evs, _ = self.w.update(10, 3.5)
        self.assertEqual(evs, [lv.EV_RESTARTED, lv.EV_BACK])

    def test_frozen_from_first_reading(self):
        self.w.update(42, 0.0)
        evs = self.run_frozen(42, TICK, 2.0)
        self.assertEqual(evs, [lv.EV_DOWN])
        self.assertEqual(self.w.state, lv.DOWN)

    def test_ctld_down_resets_baseline(self):
        self.w.update(1, 0.0)
        self.w.update(2, TICK)
        self.run_frozen(2, TICK, 2.0)
        self.assertEqual(self.w.state, lv.DOWN)
        self.w.ctld_down()
        self.assertEqual(self.w.state, lv.CTLD_DOWN)
        # same frozen value after ctld comes back: checking, not a false BACK
        self.assertEqual(self.w.update(2, 3.0), ([], 0.0))
        self.assertEqual(self.w.state, lv.CHECKING)

    def test_no_status_resets_baseline(self):
        self.w.update(1, 0.0)
        self.w.update(2, TICK)
        self.w.no_status()
        self.assertEqual(self.w.state, lv.NO_STATUS)
        self.assertEqual(self.w.update(1, 1.0), ([], 0.0))   # not RESTARTED
        self.assertEqual(self.w.state, lv.CHECKING)


if __name__ == "__main__":
    unittest.main()
