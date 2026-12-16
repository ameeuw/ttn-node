#!/usr/bin/env python3
"""Build the web flasher site (GitHub Pages) from published release assets.

Browsers cannot fetch release assets from github.com (no CORS headers), so the images are
served from the Pages site itself. Input is a directory the Pages workflow fills:

    <input>/releases.json           GitHub API list of releases (gh api repos/<repo>/releases)
    <input>/<tag>/ttn-node-<env>.json          metadata written by release/pio_release.py
    <input>/<tag>/ttn-node-<env>.factory.bin   merged image for offset 0x0

Output (default _site/):

    index.html, flasher.js, flasher.css, boards/ copied from release/site/
    esp-web-tools/                                ESP Web Tools, vendored from its npm package
    releases.json                                 index the page reads
    firmware/<tag>/<env>/manifest.json            ESP Web Tools manifest
    firmware/<tag>/<env>/<part>.bin               the parts of the factory image

The factory image is cut back into its parts (bootloader, partition table, otadata, app,
LittleFS) instead of being served whole: flashed whole it would also overwrite the NVS
partition, which lies between the partition table and the app, with 0xFF. With separate parts
an installation without "erase device" keeps the settings.

Usage: pages_build.py --input <dir> [--output _site] [--esp-web-tools <tarball>]
       pages_build.py --input <dir> --list-tags     (tags whose assets the site needs)
Needs only the Python standard library.
"""

import argparse
import base64
import datetime
import hashlib
import io
import json
import os
import re
import shutil
import sys
import tarfile
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))

# Newest releases kept on the site. One release is ~20 MB (five boards, app + file system
# each), so ten stay far below the 1 GB limit of GitHub Pages and keep the deploy quick.
# Older releases remain downloadable on the GitHub releases page.
MAX_RELEASES = 10
MAX_SITE_BYTES = 900 * 1024 * 1024

# ESP Web Tools (Apache-2.0), pinned by version and by the integrity hash of the npm registry.
ESP_WEB_TOOLS_VERSION = "10.5.2"
ESP_WEB_TOOLS_URL = "https://registry.npmjs.org/esp-web-tools/-/esp-web-tools-%s.tgz" % ESP_WEB_TOOLS_VERSION
ESP_WEB_TOOLS_SHA512 = "i5qsHv1bnrb/9gmKEN7qIaDTMOMy6OctrgFVXStrU2s79erY2Z7IKydveNk0eDhQTarfwyR4eXspOUIF6kYawg=="

SAFE_NAME = re.compile(r"^[0-9A-Za-z][0-9A-Za-z._+-]*$")
CHIP_FAMILIES = ("ESP32", "ESP32-S2", "ESP32-S3", "ESP32-C3", "ESP32-C6")


def fail(message):
    sys.exit("pages_build: " + message)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def vendor_esp_web_tools(tarball, out_dir):
    """Unpack dist/web (and the license) of the pinned ESP Web Tools package into out_dir."""
    if tarball:
        with open(tarball, "rb") as fp:
            data = fp.read()
    else:
        print("esp-web-tools: " + ESP_WEB_TOOLS_URL)
        with urllib.request.urlopen(ESP_WEB_TOOLS_URL, timeout=60) as response:
            data = response.read()
    digest = base64.b64encode(hashlib.sha512(data).digest()).decode()
    if digest != ESP_WEB_TOOLS_SHA512:
        fail("esp-web-tools %s: sha512 of the package does not match the pinned value" % ESP_WEB_TOOLS_VERSION)

    os.makedirs(out_dir)
    count = 0
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        for member in tar.getmembers():
            if not member.isfile():
                continue
            if member.name == "package/LICENSE":
                name = "LICENSE"
            elif member.name.startswith("package/dist/web/"):
                name = member.name[len("package/dist/web/"):]
            else:
                continue
            if "/" in name or not SAFE_NAME.match(name):  # flat directory of plain file names
                fail("esp-web-tools: unexpected file %r in the package" % member.name)
            with open(os.path.join(out_dir, name), "wb") as fp:
                fp.write(tar.extractfile(member).read())
            count += 1
    if not os.path.isfile(os.path.join(out_dir, "install-button.js")):
        fail("esp-web-tools: install-button.js not found in the package")
    print("esp-web-tools: %s, %d files" % (ESP_WEB_TOOLS_VERSION, count))


def build_board(tag, board, src_dir, out_dir, repo):
    """Cut one board's factory image into parts and write its manifest. Returns the index entry,
    or None when the release has no image for this board."""
    env = board["env"]
    meta_path = os.path.join(src_dir, "ttn-node-%s.json" % env)
    if not os.path.isfile(meta_path):
        return None
    with open(meta_path) as fp:
        meta = json.load(fp)

    factory_name = "ttn-node-%s.factory.bin" % env
    if meta.get("env") != env or meta.get("factory", {}).get("file") != factory_name:
        fail("%s/%s: metadata does not belong to this board" % (tag, env))
    if meta.get("chipFamily") not in CHIP_FAMILIES:
        fail("%s/%s: unknown chip family %r" % (tag, env, meta.get("chipFamily")))
    with open(os.path.join(src_dir, factory_name), "rb") as fp:
        image = fp.read()
    if sha256(image) != meta["factory"]["sha256"]:
        fail("%s/%s: sha256 of the factory image does not match its metadata" % (tag, env))

    features = meta.get("features")
    if features is not None:
        features = [{"id": str(f["id"]), "label": str(f["label"])} for f in features]

    os.makedirs(out_dir)
    parts, end = [], 0
    for part in sorted(meta["parts"], key=lambda p: p["offset"]):
        name, offset, size = part["name"], int(part["offset"]), int(part["size"])
        if not SAFE_NAME.match(name):
            fail("%s/%s: bad part name %r" % (tag, env, name))
        if offset < end or size <= 0 or offset + size > len(image):
            fail("%s/%s: part %s is outside the factory image or overlaps" % (tag, env, name))
        data = image[offset : offset + size]
        if sha256(data) != part["sha256"]:
            fail("%s/%s: sha256 of part %s does not match its metadata" % (tag, env, name))
        end = offset + size
        with open(os.path.join(out_dir, name + ".bin"), "wb") as fp:
            fp.write(data)
        parts.append({"name": name, "offset": offset, "size": size})

    # No part may touch a partition that holds settings (NVS): that is what makes an
    # installation without erase keep them.
    kept = [p for p in meta.get("partitions", []) if p["type"] == "data" and p["subtype"] == "nvs"]
    for nvs in kept:
        for part in parts:
            if part["offset"] < nvs["offset"] + nvs["size"] and nvs["offset"] < part["offset"] + part["size"]:
                fail("%s/%s: part %s overlaps the %s partition" % (tag, env, part["name"], nvs["name"]))

    manifest = {
        "name": "ttn-node for " + board["title"],
        "version": tag,
        "new_install_prompt_erase": True,
        # The firmware does not speak Improv: don't wait for it after flashing.
        "new_install_improv_wait_time": 0,
        "builds": [
            {
                "chipFamily": meta["chipFamily"],
                "parts": [{"path": p["name"] + ".bin", "offset": p["offset"]} for p in parts],
            }
        ],
    }
    with open(os.path.join(out_dir, "manifest.json"), "w") as fp:
        json.dump(manifest, fp, indent=2)
        fp.write("\n")

    return {
        "manifest": "firmware/%s/%s/manifest.json" % (tag, env),
        "chipFamily": meta["chipFamily"],
        "flashSize": meta.get("flashSize"),
        # deduced from the build by release/pio_release.py; None for releases made before that
        "features": features,
        "version": meta.get("version"),
        "parts": parts,
        "bytes": sum(p["size"] for p in parts),
        "factory": {
            "url": "https://github.com/%s/releases/download/%s/%s" % (repo, tag, factory_name),
            "size": len(image),
            "sha256": meta["factory"]["sha256"],
        },
    }


IMAGE_TYPES = (".webp", ".jpg", ".jpeg", ".png", ".svg")


def board_entry(board):
    """What the page needs of a board in boards.json. The picture is optional."""
    entry = {
        "env": board["env"],
        "title": board["title"],
        "summary": board.get("summary", ""),
        "notes": board.get("notes", []),
        "image": None,
        "imageAlt": board.get("imageAlt") or "Photo of the " + board["title"],
    }
    image = board.get("image")
    if image:
        folder, _, name = image.rpartition("/")
        if folder != "boards" or not SAFE_NAME.match(name) or not name.lower().endswith(IMAGE_TYPES):
            fail("boards.json: image of %s must be boards/<file> (%s)" % (board["env"], ", ".join(IMAGE_TYPES)))
        if not os.path.isfile(os.path.join(HERE, "site", "boards", name)):
            fail("boards.json: %s of %s is not in release/site/" % (image, board["env"]))
        entry["image"] = image
    return entry


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--input", required=True, help="directory with releases.json and <tag>/ asset folders")
    parser.add_argument("--output", default="_site", help="site directory to create (default: _site)")
    parser.add_argument("--repo", default="ameeuw/ttn-node", help="GitHub repository, for links")
    parser.add_argument("--list-tags", action="store_true", help="only print the tags whose assets are needed")
    parser.add_argument("--require-features", action="store_true",
                        help="fail when a board of the newest release has no feature list (CI)")
    parser.add_argument("--esp-web-tools", metavar="TGZ", help="npm package tarball instead of downloading it")
    args = parser.parse_args()

    with open(os.path.join(HERE, "boards.json")) as fp:
        boards = json.load(fp)["boards"]
    with open(os.path.join(args.input, "releases.json")) as fp:
        api_releases = json.load(fp)

    # Candidates: the newest MAX_RELEASES published releases (no drafts).
    published = [r for r in api_releases if not r.get("draft") and r.get("published_at")]
    published.sort(key=lambda r: r["published_at"], reverse=True)
    published = [r for r in published if SAFE_NAME.match(r["tag_name"])][:MAX_RELEASES]
    if args.list_tags:
        print("\n".join(r["tag_name"] for r in published))
        return

    if os.path.exists(args.output):
        shutil.rmtree(args.output)
    shutil.copytree(os.path.join(HERE, "site"), args.output)
    vendor_esp_web_tools(args.esp_web_tools, os.path.join(args.output, "esp-web-tools"))

    releases = []
    for release in published:
        tag = release["tag_name"]
        src_dir = os.path.join(args.input, tag)
        entries = {}
        for board in boards:
            out_dir = os.path.join(args.output, "firmware", tag, board["env"])
            entry = build_board(tag, board, src_dir, out_dir, args.repo) if os.path.isdir(src_dir) else None
            if entry:
                entries[board["env"]] = entry
        if not entries:
            print("skip %s: no firmware images attached" % tag)
            continue
        releases.append(
            {
                "tag": tag,
                "name": release.get("name") or tag,
                "published": release["published_at"],
                "prerelease": bool(release.get("prerelease")),
                "url": release.get("html_url") or "https://github.com/%s/releases/tag/%s" % (args.repo, tag),
                "boards": entries,
            }
        )
        print("%s: %s" % (tag, ", ".join(entries)))

    if args.require_features:
        if not releases:
            fail("--require-features: no release with images")
        for board in boards:
            entry = releases[0]["boards"].get(board["env"])
            if not entry or not entry["features"]:
                fail("--require-features: %s of %s has no feature list" % (board["env"], releases[0]["tag"]))

    index = {
        "generated": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "repo": args.repo,
        "maxReleases": MAX_RELEASES,
        "boards": [board_entry(b) for b in boards],
        "releases": releases,
    }
    with open(os.path.join(args.output, "releases.json"), "w") as fp:
        json.dump(index, fp, indent=2)
        fp.write("\n")

    total = sum(os.path.getsize(os.path.join(d, f)) for d, _, files in os.walk(args.output) for f in files)
    print("site: %d releases, %.1f MB in %s" % (len(releases), total / 1e6, args.output))
    if total > MAX_SITE_BYTES:
        fail("site is larger than %d MB: lower MAX_RELEASES" % (MAX_SITE_BYTES // (1024 * 1024)))


if __name__ == "__main__":
    main()
