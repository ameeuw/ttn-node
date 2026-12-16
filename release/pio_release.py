# PlatformIO target `release`: the images a GitHub release offers for one board.
#
#   pio run -e <env>               -> firmware.bin, bootloader.bin, partitions.bin
#   pio run -e <env> -t buildfs    -> littlefs.bin (web UI)
#   pio run -e <env> -t release    -> dist/
#
#   dist/ttn-node-<env>.bin          app image (flash at the app offset)
#   dist/ttn-node-<env>.littlefs.bin web UI file system image
#   dist/ttn-node-<env>.factory.bin  everything in one image for offset 0x0
#   dist/ttn-node-<env>.json         what is where (offsets, sizes, sha256) and the features
#                                    of the board, read by release/pages_build.py for the
#                                    web flasher
#
# The features (radio chip, GPS, PMU, display ...) are not typed by hand: the compiler of the
# environment preprocesses release/features-probe.h and the board's board.cpp with all flags
# of the environment, see release/features.py.
#
# Offsets come from PlatformIO itself (the values `pio run -t upload` uses) and from the env's
# partition table. Set TTN_NODE_RELEASE=1 and TTN_NODE_VERSION=<tag> for a real release build
# (see extra_script.py); the release workflow does.
Import("env")
Import("projenv")  # the environment the project sources are compiled with

import hashlib
import json
import os
import shlex
import subprocess
import sys

sys.path.insert(0, os.path.join(env.subst("$PROJECT_DIR"), "release"))
import features as board_features

CHIP_FAMILY = {  # ESP Web Tools names
    "esp32": "ESP32",
    "esp32s2": "ESP32-S2",
    "esp32s3": "ESP32-S3",
    "esp32c3": "ESP32-C3",
    "esp32c6": "ESP32-C6",
}
FS_SUBTYPES = ("spiffs", "littlefs", "fat")


def parse_size(value):
    value = str(value).strip()
    for suffix, factor in (("K", 1024), ("M", 1024 * 1024)):
        if value.upper().endswith(suffix):
            return int(value[:-1], 0) * factor
    return int(value, 0)


def read_partitions(csv_path):
    """Partition table rows as dicts; offsets left empty in the CSV are calculated."""
    rows, next_offset = [], 0
    with open(csv_path) as fp:
        for line in fp:
            line = line.split("#")[0].strip()
            tokens = [t.strip() for t in line.split(",")]
            if len(tokens) < 5:
                continue
            align = 0x10000 if tokens[1] in ("0", "app") else 4
            offset = parse_size(tokens[3]) if tokens[3] else (next_offset + align - 1) & ~(align - 1)
            size = parse_size(tokens[4])
            rows.append({"name": tokens[0], "type": tokens[1], "subtype": tokens[2], "offset": offset, "size": size})
            next_offset = offset + size
    return rows


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for block in iter(lambda: fp.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def preprocess(path):
    """Preprocessor output of `path` with the flags the project sources are compiled with."""
    cmd = [projenv.subst("$CXX"), "-E", "-x", "c++"]
    # without -MMD: no dependency files next to the project
    cmd += [f for f in shlex.split(projenv.subst("$CCFLAGS $CXXFLAGS")) if f not in ("-MMD", "-MD", "-MP")]
    for define in projenv.get("CPPDEFINES", []):
        # "NAME", ("NAME", value) or {"NAME": value}; values are written as for a shell
        pairs = define.items() if isinstance(define, dict) else [define if isinstance(define, (tuple, list)) else (define,)]
        for pair in pairs:
            text = "=".join(projenv.subst(str(item)) for item in pair if item is not None)
            cmd.append("-D" + " ".join(shlex.split(text)))
    cmd += ["-I" + projenv.subst(str(d)) for d in projenv.get("CPPPATH", [])]
    result = subprocess.run(cmd + [path], capture_output=True, text=True, cwd=projenv.subst("$PROJECT_DIR"))
    if result.returncode != 0:
        sys.exit("release: preprocessing %s failed:\n%s" % (path, result.stderr[-2000:]))
    return result.stdout


def deduce_features():
    project = projenv.subst("$PROJECT_DIR")
    # The board folder is the one on the include path (-I src/boards/<name>, platformio.ini).
    folders = [
        projenv.subst(str(d)) for d in projenv.get("CPPPATH", [])
        if os.path.isfile(os.path.join(project, projenv.subst(str(d)), "board-config.h"))
        or os.path.isfile(os.path.join(projenv.subst(str(d)), "board-config.h"))
    ]
    if len(folders) != 1:
        sys.exit("release: expected one board folder on the include path, found %r" % folders)
    board_cpp = os.path.join(project, folders[0], "board.cpp")
    try:
        probe = board_features.parse_probe(preprocess(os.path.join(project, "release", "features-probe.h")))
        board = board_features.parse_board_source(preprocess(board_cpp))
        return board_features.feature_list(probe, board)
    except board_features.FeatureError as error:
        sys.exit("release: %s" % error)


def build_release(source, target, env):
    build_dir = env.subst("$BUILD_DIR")
    pioenv = env.subst("$PIOENV")
    board = env.BoardConfig()
    mcu = board.get("build.mcu", "esp32")
    # board_build.flash_size (platformio.ini) wins over the board definition, as for the
    # partition table: the T-Beam 1W builds on a devkit definition with a smaller flash.
    flash_size = board.get("build.flash_size", board.get("upload.flash_size", "4MB"))
    dist = os.path.join(env.subst("$PROJECT_DIR"), "dist")
    base = "ttn-node-" + pioenv

    feature_list = deduce_features()

    partitions = read_partitions(env.subst("$PARTITIONS_TABLE_CSV"))
    app = next(p for p in partitions if p["subtype"] == "ota_0")
    fs = [p for p in partitions if p["type"] == "data" and p["subtype"] in FS_SUBTYPES][-1]
    if app["offset"] != int(env.subst("$ESP32_APP_OFFSET"), 0):
        sys.exit("release: app offset of the partition table and of PlatformIO differ")

    # name, offset, file: bootloader/partition table/otadata as PlatformIO flashes them
    parts = []
    for offset, path in env.get("FLASH_EXTRA_IMAGES", []):
        path = env.subst(path)
        name = os.path.splitext(os.path.basename(path))[0]
        parts.append((name, int(env.subst(offset), 0), path))
    parts.append(("app", app["offset"], os.path.join(build_dir, env.subst("${PROGNAME}.bin"))))
    parts.append(("littlefs", fs["offset"], os.path.join(build_dir, env.subst("${ESP32_FS_IMAGE_NAME}.bin"))))
    parts.sort(key=lambda p: p[1])

    flash_bytes = parse_size(flash_size.replace("MB", "M"))
    end = 0
    for name, offset, path in parts:
        if not os.path.isfile(path):
            hint = " (run `pio run -e %s -t buildfs` first)" % pioenv if name == "littlefs" else ""
            sys.exit("release: %s is missing%s" % (path, hint))
        size = os.path.getsize(path)
        if offset < end:
            sys.exit("release: %s at 0x%x overlaps the image before it" % (name, offset))
        end = offset + size
        limit = {"app": app, "littlefs": fs}.get(name)
        if limit and size > limit["size"]:
            sys.exit("release: %s (%d bytes) does not fit its partition (%d bytes)" % (name, size, limit["size"]))
    if end > flash_bytes:
        sys.exit("release: images end at 0x%x, behind the %s flash" % (end, flash_size))

    os.makedirs(dist, exist_ok=True)
    factory = os.path.join(dist, base + ".factory.bin")
    # Flash mode and frequency stay as PlatformIO built them into the image headers. The flash
    # size is set explicitly: esptool writes it into the bootloader header (and renews the
    # header's hash). `pio run -t upload` gets the same result with "--flash-size detect"; a
    # web flasher writes the image as it is, and the bootloader refuses a partition table that
    # is larger than the size in its header.
    cmd = [
        env.subst("$OBJCOPY").strip('"'), "--chip", mcu, "merge-bin",
        "--output", factory,
        "--flash-mode", "keep", "--flash-freq", "keep", "--flash-size", flash_size,
    ]
    for name, offset, path in parts:
        cmd += [hex(offset), path]
    print("release: " + " ".join(cmd))
    subprocess.run(cmd, check=True)

    # The merged image must be the parts at their offsets with 0xFF in the gaps. Only the
    # bootloader may differ: flash size in its header (byte 3) and the SHA-256 at its end.
    with open(factory, "rb") as fp:
        image = fp.read()
    expected = bytearray(b"\xff" * len(image))
    for name, offset, path in parts:
        with open(path, "rb") as fp:
            data = fp.read()
        if name == "bootloader":
            merged = image[offset : offset + len(data)]
            if merged[:3] != data[:3] or merged[4:-32] != data[4:-32]:
                sys.exit("release: bootloader differs in more than its flash size in the factory image")
            data = merged
        expected[offset : offset + len(data)] = data
    if image != bytes(expected):
        sys.exit("release: factory image is not the parts at their offsets with 0xFF in the gaps")

    files = {"app": base + ".bin", "littlefs": base + ".littlefs.bin"}
    meta_parts = []
    for name, offset, path in parts:
        # as in the factory image (the bootloader of a board with another flash size than its
        # board definition differs from the build output)
        data = image[offset : offset + os.path.getsize(path)]
        entry = {"name": name, "offset": offset, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        if name in files:
            with open(os.path.join(dist, files[name]), "wb") as dst:
                dst.write(data)
            entry["file"] = files[name]
        meta_parts.append(entry)

    meta = {
        "name": "ttn-node",
        "env": pioenv,
        "version": env.get("TTN_NODE_VERSION", "dev"),
        "release": os.environ.get("TTN_NODE_RELEASE", "") not in ("", "0"),
        "chip": mcu,
        "chipFamily": CHIP_FAMILY.get(mcu, mcu.upper()),
        "flashSize": flash_size,
        "features": feature_list,
        "factory": {"file": base + ".factory.bin", "offset": 0, "size": len(image), "sha256": sha256(factory)},
        "parts": meta_parts,
        "partitions": partitions,
    }
    with open(os.path.join(dist, base + ".json"), "w") as fp:
        json.dump(meta, fp, indent=2)
        fp.write("\n")

    print("release: %s %s (%s, %s flash)" % (pioenv, meta["version"], meta["chipFamily"], flash_size))
    print("release:   features: " + ", ".join(f["label"] for f in feature_list))
    for entry in meta_parts:
        print("release:   0x%06x  %-12s %8d bytes" % (entry["offset"], entry["name"], entry["size"]))
    print("release:   factory image %d bytes -> dist/%s" % (len(image), base + ".factory.bin"))


env.AddCustomTarget(
    name="release",
    dependencies="$BUILD_DIR/${PROGNAME}.bin",
    actions=build_release,
    title="Release images",
    description="App, LittleFS and merged factory image in dist/ (run buildfs first)",
    always_build=True,
)
