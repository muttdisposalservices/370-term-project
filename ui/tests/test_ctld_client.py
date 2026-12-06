import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import ctld_client as cc  # noqa: E402

# as ctld_proto_fmt_meters writes it (%.17g doubles)
M9 = "METERS 0.5 0.25000000000000001 1 0.89999999999999991 3 123456 0 6 77"


class TestMeters(unittest.TestCase):
    def test_nine_fields(self):
        m = cc.parse_meters(M9)
        self.assertEqual(m["peak_source"], 0.5)
        self.assertAlmostEqual(m["peak_system"], 0.25)
        self.assertEqual(m["peak_out"], 1.0)
        self.assertAlmostEqual(m["gain_min"], 0.9)
        self.assertEqual(m["xruns"], 3)
        self.assertEqual(m["heartbeat"], 123456)
        self.assertEqual(m["window"], 77)
        self.assertNotIn("bypass", m)

    def test_ten_fields_bypass(self):
        m = cc.parse_meters(M9 + " 1")
        self.assertEqual(m["bypass"], 1)
        self.assertEqual(m["heartbeat"], 123456)

    def test_mute_names(self):
        m = cc.parse_meters(M9)
        self.assertEqual(m["mute_name"], "muted")
        self.assertEqual(m["mute_reasons"], ["selfcheck", "params"])
        m = cc.parse_meters("METERS 0 0 0 1 0 1 2 0 1")
        self.assertEqual(m["mute_name"], "live")
        self.assertEqual(m["mute_reasons"], [])
        m = cc.parse_meters("METERS 0 0 0 1 0 1 1 1 1")
        self.assertEqual(m["mute_name"], "fading_in")
        self.assertEqual(m["mute_reasons"], ["lock"])

    def test_wrong_field_count(self):
        for line in ("METERS 0 0 0 1 0 1 2 0", "METERS 0 0 0 1 0 1 2 0 1 0 0", "METERS"):
            with self.assertRaises(ValueError, msg=line):
                cc.parse_meters(line)

    def test_not_a_number(self):
        for line in ("METERS x 0 0 1 0 1 2 0 1", "METERS 0 0 0 1 0 1.5 2 0 1",
                     "METERS nan 0 0 1 0 1 2 0 1", "METERS 0 0 0 1 -1 1 2 0 1"):
            with self.assertRaises(ValueError, msg=line):
                cc.parse_meters(line)

    def test_wrong_verb(self):
        with self.assertRaises(ValueError):
            cc.parse_meters("PRESET default BYPASS 0 CEILING -1")
        with self.assertRaises(ValueError):
            cc.parse_meters("")

    def test_err_raises_ctld_error(self):
        with self.assertRaises(cc.CtldError) as cm:
            cc.parse_meters("ERR 4 status not available yet")
        self.assertEqual(cm.exception.code, cc.ERR_NO_STATUS)
        self.assertEqual(cm.exception.msg, "status not available yet")


class TestOthers(unittest.TestCase):
    def test_parse_err(self):
        self.assertEqual(cc.parse_err("ERR 2 no such preset"), (2, "no such preset"))
        self.assertEqual(cc.parse_err("ERR 1"), (1, ""))
        self.assertIsNone(cc.parse_err("OK"))
        self.assertIsNone(cc.parse_err("ERR x y"))

    def test_preset(self):
        p = cc.parse_preset("PRESET live_1 BYPASS 1 CEILING -1.5")
        self.assertEqual(p, {"name": "live_1", "bypass": 1, "ceiling_dbfs": -1.5})
        for line in ("PRESET a BYPASS 2 CEILING -1", "PRESET a/b BYPASS 0 CEILING -1",
                     "PRESET a BYPASS 0 CEILING inf", "PRESET a BYPASS 0", "OK"):
            with self.assertRaises(ValueError, msg=line):
                cc.parse_preset(line)

    def test_presets(self):
        self.assertEqual(cc.parse_presets("PRESETS a b-c d_1"), ["a", "b-c", "d_1"])
        self.assertEqual(cc.parse_presets("PRESETS"), [])
        with self.assertRaises(ValueError):
            cc.parse_presets("PRESETS ok bad.name")
        with self.assertRaises(cc.CtldError):
            cc.parse_presets("ERR 1 bad request")


if __name__ == "__main__":
    unittest.main()
