# PlatformIO hook: build the web UI (web/) before the LittleFS image is created.
#   pio run -e <env> -t buildfs    -> npm build + data/ refresh + littlefs.bin
#   pio run -e <env> -t uploadfs   -> same, then flash it
# Needs node/npm on PATH (any current LTS).
Import("env")

import os
import shutil
import subprocess

PROJECT = env.subst("$PROJECT_DIR")
WEB = os.path.join(PROJECT, "web")
BUILD = os.path.join(WEB, "build")
DATA = os.path.join(PROJECT, "data")


def run(cmd):
    print("web-ui: " + " ".join(cmd))
    subprocess.run(cmd, cwd=WEB, check=True)


def build_web_ui(source, target, env):
    npm = shutil.which("npm")
    if npm is None:
        raise SystemExit("web-ui: npm not found on PATH (needed to build web/ into data/)")
    if not os.path.isdir(os.path.join(WEB, "node_modules")):
        run([npm, "ci", "--no-audit", "--no-fund"])
    run([npm, "run", "build"])

    # data/ is generated: replace it completely with the build output
    shutil.rmtree(DATA, ignore_errors=True)
    shutil.copytree(BUILD, DATA)
    for name in sorted(os.listdir(DATA)):
        print("web-ui: data/%s (%d bytes)" % (name, os.path.getsize(os.path.join(DATA, name))))


env.AddPreAction("$BUILD_DIR/littlefs.bin", build_web_ui)
