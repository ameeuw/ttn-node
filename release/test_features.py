"""Host test of release/features.py: python3 -m unittest discover -s release"""

import os
import shutil
import subprocess
import unittest

import features

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

BOARD_CPP = """# 1 "src/boards/x/board.cpp"
# 1 "include/board.h" 1
class SX1261; U8X8_SSD1306_128X64_NONAME_HW_I2C other;
# 2 "src/boards/x/board.cpp" 2
%s
"""


class ParseProbe(unittest.TestCase):
    def test_values_and_markers(self):
        text = "junk\nttn_feature_probe_begin\n# 5 \"x\"\nttn_feature gps\n\nttn_feature battery_adc 2\nttn_feature_probe_end\n"
        self.assertEqual(features.parse_probe(text), {"gps": None, "battery_adc": "2"})

    def test_missing_marker(self):
        with self.assertRaises(features.FeatureError):
            features.parse_probe("ttn_feature gps\n")

    def test_unexpected_line(self):
        with self.assertRaises(features.FeatureError):
            features.parse_probe("ttn_feature_probe_begin\nint x;\nttn_feature_probe_end\n")


class ParseBoardSource(unittest.TestCase):
    def test_plain_class(self):
        text = BOARD_CPP % "SX1262 radioModule = new Module(8, 14, 12, 13);"
        self.assertEqual(features.parse_board_source(text), {"radio": "SX1262", "display": None})

    def test_template_and_display(self):
        text = BOARD_CPP % (
            "SX127xDio1Irq<SX1276> radioModule = new Module(18, 26, 23, 33);\n"
            "U8X8_SH1106_128X64_NONAME_HW_I2C displayImpl(255, 9, 8);"
        )
        self.assertEqual(features.parse_board_source(text), {"radio": "SX1276", "display": "SH1106"})

    def test_subclass(self):
        text = BOARD_CPP % "class SX1262ExternalPA : public SX1262 {};\nSX1262ExternalPA radioModule(new Module(1, 2, 3, 4));"
        self.assertEqual(features.parse_board_source(text)["radio"], "SX1262")

    def test_includes_are_ignored(self):
        self.assertEqual(features.parse_board_source(BOARD_CPP % ""), {"radio": None, "display": None})


class FeatureList(unittest.TestCase):
    def test_order_and_labels(self):
        probe = {"gps": None, "battery_adc": "2", "temperature": None, "display": None, "external_pa": "10", "psram": None}
        result = features.feature_list(probe, {"radio": "SX1262", "display": "SH1106"})
        self.assertEqual(
            [f["label"] for f in result],
            ["LoRa SX1262", "External power amplifier", "GPS", "Battery voltage (2 cells)", "Board temperature",
             "OLED display (SH1106)", "PSRAM"],
        )

    def test_no_radio_found(self):
        with self.assertRaises(features.FeatureError):
            features.feature_list({"gps": None}, {"radio": None, "display": None})

    def test_empty(self):
        with self.assertRaises(features.FeatureError):
            features.feature_list({"no_radio": None}, {"radio": None, "display": None})

    def test_display_without_driver(self):
        with self.assertRaises(features.FeatureError):
            features.feature_list({"display": None}, {"radio": "SX1276", "display": None})


@unittest.skipUnless(shutil.which("cpp") or shutil.which("gcc"), "no C preprocessor")
class ProbeHeader(unittest.TestCase):
    """features-probe.h itself, preprocessed with the host compiler against every board-config.h.
    (The release build uses the board's own compiler and all flags of its environment.)"""

    def probe(self, board, defines=()):
        cc = shutil.which("gcc") or shutil.which("cpp")
        cmd = [cc, "-E", "-P", "-x", "c", "-I", os.path.join(ROOT, "src", "boards", board)]
        cmd += ["-D" + d for d in defines] + [os.path.join(HERE, "features-probe.h")]
        out = subprocess.run(cmd, capture_output=True, text=True, check=True).stdout
        return features.parse_probe(out)

    def test_every_board_preprocesses(self):
        boards = sorted(os.listdir(os.path.join(ROOT, "src", "boards")))
        self.assertTrue(boards)
        for board in boards:
            with self.subTest(board=board):
                self.probe(board)

    def test_tbeam(self):
        self.assertEqual(set(self.probe("tbeam", ["USE_DISPLAY"])), {"gps", "pmu", "battery_pmu", "display"})

    def test_tbeam_1w(self):
        probe = self.probe("tbeam-1w", ["USE_DISPLAY", "BOARD_HAS_PSRAM"])
        self.assertEqual(set(probe), {"external_pa", "gps", "battery_adc", "temperature", "display", "psram"})
        self.assertEqual(probe["battery_adc"], "2")

    def test_flags_decide(self):
        self.assertNotIn("display", self.probe("tbeam"))
        self.assertIn("epaper", self.probe("heltec-wireless-paper", ["USE_DISPLAY"]))
        self.assertIn("no_radio", self.probe("lolin-d32"))


if __name__ == "__main__":
    unittest.main()
