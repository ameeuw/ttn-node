"""Feature list of a board, from preprocessor output (see features-probe.h).

Pure functions, used by release/pio_release.py and tested by release/test_features.py:
  parse_probe(text)        preprocessed features-probe.h -> {id: value or None}
  parse_board_source(text) preprocessed src/boards/<name>/board.cpp -> radio chip, display driver
  feature_list(...)        both -> [{"id": ..., "label": ...}] in display order
"""

import re


class FeatureError(Exception):
    pass


def parse_probe(text):
    """The `ttn_feature <id> [<value>]` lines between the begin and end markers."""
    lines = [line.strip() for line in text.splitlines()]
    try:
        begin = lines.index("ttn_feature_probe_begin")
        end = lines.index("ttn_feature_probe_end")
    except ValueError:
        raise FeatureError("feature probe: begin/end marker missing in the preprocessor output")
    found = {}
    for line in lines[begin + 1 : end]:
        if not line or line.startswith("#"):
            continue
        match = re.fullmatch(r"ttn_feature\s+([a-z_]+)(?:\s+(.+))?", line)
        if not match:
            raise FeatureError("feature probe: unexpected line %r" % line)
        found[match.group(1)] = match.group(2)
    return found


def own_lines(text, filename):
    """Lines of preprocessor output that come from `filename` itself, not from its includes."""
    current, kept = False, []
    for line in text.splitlines():
        marker = re.match(r'#(?:line)?\s+\d+\s+"([^"]*)"', line)
        if marker:
            current = marker.group(1).replace("\\\\", "/").replace("\\", "/").endswith(filename)
        elif current:
            kept.append(line)
    return "\n".join(kept)


def parse_board_source(text):
    """Radio chip and display driver from the preprocessed board.cpp of a board.

    The radio is the type in the definition of `radioModule` (SX1262, SX127xDio1Irq<SX1276>,
    a subclass named SX1262...), the display the U8x8 class of `displayImpl`.
    """
    source = own_lines(text, "board.cpp")
    radio = None
    match = re.search(r"^[^\n;{}]*\bradioModule\b", source, re.M)
    if match:
        chips = re.findall(r"SX1[0-9]{3}", match.group(0))
        radio = chips[-1] if chips else None
    display = None
    match = re.search(r"\bU8X8_([A-Z0-9]+)_\w+\s+displayImpl\b", source)
    if match:
        display = match.group(1)
    return {"radio": radio, "display": display}


OLED_DRIVERS = ("SSD1306", "SH1106", "SH1107", "SSD1309")


def feature_list(probe, board):
    """Features in display order. Raises FeatureError when the result makes no sense."""
    features = []

    def add(key, label):
        features.append({"id": key, "label": label})

    if "no_radio" not in probe:
        if not board.get("radio"):
            raise FeatureError("features: no radio chip found in board.cpp (and NO_RADIO is not set)")
        add("radio", "LoRa " + board["radio"])
        if "external_pa" in probe:
            add("external_pa", "External power amplifier")
    if "gps" in probe:
        add("gps", "GPS")
    if "pmu" in probe:
        add("pmu", "Power management (AXP)")
    if "battery_pmu" in probe:
        add("battery", "Battery status")
    if "battery_adc" in probe:
        cells = int(str(probe["battery_adc"]).strip(), 0)
        add("battery", "Battery voltage" + (" (%d cells)" % cells if cells > 1 else ""))
    if "temperature" in probe:
        add("temperature", "Board temperature")
    if "epaper" in probe:
        add("display", "E-paper display")
    elif "display" in probe:
        driver = board.get("display")
        if not driver:
            raise FeatureError("features: USE_DISPLAY is set but board.cpp has no U8x8 displayImpl")
        add("display", "%s display (%s)" % ("OLED" if driver in OLED_DRIVERS else "U8x8", driver))
    if "rtc" in probe:
        add("rtc", "DS1307 clock module")
    if "sd" in probe:
        add("sd", "SD card")
    if "led" in probe:
        add("led", "Status LED")
    if "psram" in probe:
        add("psram", "PSRAM")

    if not features:
        raise FeatureError("features: the list is empty")
    return features
