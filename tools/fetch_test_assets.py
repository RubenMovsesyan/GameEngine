#!/usr/bin/env python3
"""Downloads the test asset set into test_assets/ (not in git): real textures and models to
load and cook, for timing source vs. cooked loads (roadmap/cooked-textures.md).

    python3 tools/fetch_test_assets.py            # everything missing (~160 MB)
    python3 tools/fetch_test_assets.py --list     # what it would fetch, and the sizes

Everything comes from Poly Haven (polyhaven.com), all CC0: no attribution owed, nothing to
add to roadmap/licensing.md. Files already there with the right size are skipped, so running
it again only fetches what's new or broken.

Layout:
    test_assets/textures/<asset>/<asset>_<map>_<res>.<ext>   map: diff (colour, sRGB),
                                                             nor_gl (normal, OpenGL Y+),
                                                             arm (AO/roughness/metal: data)
    test_assets/models/<asset>/<asset>_<res>.gltf + .bin + textures/
"""

import argparse
import json
import os
import sys
import urllib.request

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "test_assets")
API = "https://api.polyhaven.com"
USER_AGENT = "gameengine-test-assets/1.0"

# (asset, resolution, file format): a spread of sizes and of decoders. JPEG is what most
# sources are; PNG decodes far slower, which is where cooking should win the most.
TEXTURES = [
    *[(name, "2k", "jpg") for name in (
        "plywood", "coast_sand_rocks_02", "laminate_floor_02", "concrete_floor_worn_001",
        "metal_plate", "green_metal_rust", "bark_brown_02", "wood_table_001")],
    *[(name, "4k", "jpg") for name in ("rock_wall_08", "weathered_brown_planks")],
    *[(name, "1k", "png") for name in ("marble_01", "painted_plaster_wall", "rust_coarse_01", "wood_floor")],
]
# Poly Haven's map names -> ours.
MAPS = {"Diffuse": "diff", "nor_gl": "nor_gl", "arm": "arm"}

# (asset, resolution): glTF with external textures, for the glTF -> cooked lookup.
# grass_medium_01 has alpha-tested leaves.
MODELS = [("marble_bust_01", "2k"), ("grass_medium_01", "1k")]


def get_json(url):
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=60) as response:
        return json.load(response)


def plan():
    """[(url, path relative to ROOT, size)] for the whole set."""
    files = []
    for asset, res, ext in TEXTURES:
        info = get_json(f"{API}/files/{asset}")
        for theirs, ours in MAPS.items():
            entry = info.get(theirs, {}).get(res, {}).get(ext)
            if entry is None:
                print(f"note: {asset} has no {theirs} at {res} {ext}; skipped", file=sys.stderr)
                continue
            files.append((entry["url"], f"textures/{asset}/{asset}_{ours}_{res}.{ext}", entry["size"]))
    for asset, res in MODELS:
        info = get_json(f"{API}/files/{asset}")
        gltf = info["gltf"][res]["gltf"]
        files.append((gltf["url"], f"models/{asset}/{os.path.basename(gltf['url'])}", gltf["size"]))
        for relative, entry in gltf.get("include", {}).items():
            files.append((entry["url"], f"models/{asset}/{relative}", entry["size"]))
    return files


def fetch(url, path, size):
    tmp = path + ".part"
    os.makedirs(os.path.dirname(path), exist_ok=True)
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=120) as response, open(tmp, "wb") as out:
        while chunk := response.read(1 << 20):
            out.write(chunk)
    if os.path.getsize(tmp) != size:
        os.remove(tmp)
        raise RuntimeError(f"{url}: got {os.path.getsize(tmp)} bytes, expected {size}")
    os.replace(tmp, path)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--list", action="store_true", help="print the files and sizes, fetch nothing")
    args = parser.parse_args()

    files = plan()
    total = sum(size for _, _, size in files)
    if args.list:
        for _, relative, size in files:
            print(f"{size / 1e6:8.1f} MB  {relative}")
        print(f"{total / 1e6:8.1f} MB  in {len(files)} files")
        return 0

    root = os.path.normpath(ROOT)
    fetched = skipped = 0
    for i, (url, relative, size) in enumerate(files, 1):
        path = os.path.join(root, relative)
        if os.path.exists(path) and os.path.getsize(path) == size:
            skipped += 1
            continue
        print(f"[{i}/{len(files)}] {relative} ({size / 1e6:.1f} MB)", flush=True)
        fetch(url, path, size)
        fetched += 1
    print(f"{root}: {fetched} fetched, {skipped} already there, {total / 1e6:.0f} MB in all")
    return 0


if __name__ == "__main__":
    sys.exit(main())
