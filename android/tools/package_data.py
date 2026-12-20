#!/usr/bin/env python3
"""Package Path of Building's Lua code and data for the Android app.

Creates a zip that the app unpacks on first launch. To keep the APK small, older
passive tree versions and the timeless jewel tables are not packaged; they are
listed in remote_manifest.txt and downloaded from GitHub the first time they are used.

usage: package_data.py <repo root> <output zip> [--repo owner/name] [--ref commit]
"""
import argparse
import os
import re
import zipfile

STORED_EXT = {".png", ".jpg", ".jpeg", ".webp", ".zip", ".tga"}


def latest_tree_prefix(src):
    text = open(os.path.join(src, "GameVersions.lua"), encoding="utf-8").read()
    m = re.search(r"treeVersionList\s*=\s*\{(.*?)\}", text, re.S)
    versions = re.findall(r'"([0-9_a-z]+)"', m.group(1))
    plain = [v for v in versions if re.fullmatch(r"\d+_\d+", v)]
    return plain[-1]


def is_remote(rel, keep_prefix):
    parts = rel.split("/")
    if parts[0] == "TreeData" and len(parts) > 2 and re.fullmatch(r"\d+_\d+(_[a-z]+)*", parts[1]):
        version = parts[1]
        # keep the current tree (normal and ruthless); everything older is downloaded on demand
        return not (version == keep_prefix or version.startswith(keep_prefix + "_"))
    if rel.startswith("Data/TimelessJewelData/") and (".zip" in rel or rel.endswith(".bin")):
        return True
    return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root")
    ap.add_argument("out")
    ap.add_argument("--repo", default="ariesrising/PathOfBuilding")
    ap.add_argument("--ref", default="dev")
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    src = os.path.join(root, "src")
    keep = latest_tree_prefix(src)
    remote = []
    count = 0

    with zipfile.ZipFile(args.out, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        def add(path, arc):
            nonlocal count
            ext = os.path.splitext(path)[1].lower()
            ctype = zipfile.ZIP_STORED if ext in STORED_EXT or ".zip.part" in path else zipfile.ZIP_DEFLATED
            z.write(path, arc, compress_type=ctype)
            count += 1

        for dirpath, dirnames, filenames in os.walk(src):
            dirnames.sort()
            rel_dir = os.path.relpath(dirpath, src).replace(os.sep, "/")
            if rel_dir == "Export" or rel_dir.startswith("Export/"):
                continue
            for name in sorted(filenames):
                rel = name if rel_dir == "." else rel_dir + "/" + name
                full = os.path.join(dirpath, name)
                if is_remote(rel, keep):
                    remote.append((rel, os.path.getsize(full)))
                    continue
                add(full, rel)

        for base, arc_base in (
            (os.path.join(root, "runtime", "lua"), "lua"),
            (os.path.join(root, "android", "host", "lua"), "lua"),
            (os.path.join(root, "runtime", "SimpleGraphic"), "SimpleGraphic"),
        ):
            for dirpath, dirnames, filenames in os.walk(base):
                for name in sorted(filenames):
                    full = os.path.join(dirpath, name)
                    rel = os.path.relpath(full, base).replace(os.sep, "/")
                    add(full, arc_base + "/" + rel)

        for name in ("changelog.txt", "help.txt", "LICENSE.md"):
            add(os.path.join(root, name), name)

        manifest = open(os.path.join(root, "manifest.xml"), encoding="utf-8").read()
        manifest = re.sub(r'<Version number="([^"]*)"\s*/>',
                          r'<Version number="\1" branch="android" platform="android" />', manifest, count=1)
        z.writestr("manifest.xml", manifest)
        z.writestr("installed.cfg", "")

        lines = [
            "# Files downloaded on first use",
            "#base https://raw.githubusercontent.com/%s/%s/src/" % (args.repo, args.ref),
            "#base https://raw.githubusercontent.com/PathOfBuildingCommunity/PathOfBuilding/dev/src/",
        ]
        lines += ["%s\t%d" % r for r in remote]
        z.writestr("remote_manifest.txt", "\n".join(lines) + "\n")

    size = os.path.getsize(args.out)
    print("packaged %d files (%.1f MB), %d files (%.1f MB) left for on-demand download; kept tree %s"
          % (count, size / 1e6, len(remote), sum(r[1] for r in remote) / 1e6, keep))


if __name__ == "__main__":
    main()
