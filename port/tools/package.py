"""Packs the Release and Debug builds for the public, and makes the GitHub release.

    python port/tools/package.py              the .zip files, in build/package
    python port/tools/package.py --publish    and the release, for everyone to see

The tag is PORT_VERSION in CMakeLists.txt ("Beta 2" is beta-2, "Beta (hotfix 1)" is
beta-hotfix-1: the launcher compares them to know of updates), and the release's text is release.md, next to this file.

--publish needs all changes to be committed and pushed. It uses GitHub's program, gh;
without it, it opens the page for a new release, filled in, to drop the files on.
"""
import argparse
import os
import re
import shutil
import string
import subprocess
import sys
import urllib.parse
import webbrowser
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "build" / "package"
NOTES = Path(__file__).with_name("release.md")
REPO = "fmil95/roguetrip-pc"
PROGRAMS = ["launcher", "roguetrip", "psx"]
# Only what is named here is packed: never settings, saves, logs or a disc image.
FILES = {
    "Release": ["launcher.exe", "roguetrip.exe", "psx.dll"],
    # with its symbols: they give the functions' names in a crash report
    "Debug": ["launcher.exe", "roguetrip.exe", "psx.dll"]
    + [p + ext for p in PROGRAMS for ext in (".pdb", ".map")],
}


def run(*command, **more):
    return subprocess.run([str(c) for c in command], check=True, text=True, **more)


def git(*args, where=ROOT):
    return run("git", "-C", where, *args, capture_output=True).stdout.strip()


def version():
    text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    return re.search(r'set\(PORT_VERSION "([^"]+)"\)', text).group(1)


def runtime():
    """Visual Studio's C runtime, which not every PC has: its newest x86 one."""
    vswhere = Path(os.environ["ProgramFiles(x86)"], "Microsoft Visual Studio/Installer/vswhere.exe")
    vs = run(vswhere, "-latest", "-property", "installationPath", capture_output=True).stdout.strip()
    found = Path(vs, "VC/Redist/MSVC").glob("*/x86/Microsoft.VC*.CRT/vcruntime140.dll")
    newest = max(found, key=lambda p: [int(n) for n in p.parts[-4].split(".")], default=None)
    if newest is None:
        sys.exit("vcruntime140.dll was not found in Visual Studio's VC/Redist folder.")
    return newest


def build():
    """Both, from nothing. Under a drive letter of its own, as a .pdb has the paths
    of all sources, and those would have the name of whoever builds it."""
    free = [c for c in string.ascii_uppercase[:3:-1] if not os.path.exists(c + ":\\")]
    if not free:
        sys.exit("There is no free drive letter to build under.")
    drive = free[0] + ":"
    if OUT.exists():
        shutil.rmtree(OUT)
    OUT.mkdir(parents=True)
    run("subst", drive, ROOT)
    try:
        there = drive + "/build/package/build"
        # the linker's temporary files are named in a .pdb too
        temp = drive + "\\build\\package\\temp"
        os.mkdir(temp)
        env = dict(os.environ, TEMP=temp, TMP=temp)
        run("cmake", "-S", drive + "/", "-B", there, "-A", "Win32", env=env, stdout=subprocess.DEVNULL)
        for config in FILES:
            print(f"Building {config}...", flush=True)
            run("cmake", "--build", there, "--config", config, "--", "-v:q", "-nologo", "-clp:ErrorsOnly",
                "-m", env=env)
    finally:
        run("subst", drive, "/D")
    return OUT / "build" / "bin"


def check_private(path):
    """No path of this PC in what everyone will have."""
    data = path.read_bytes().lower()
    for private in {str(ROOT), str(Path.home())}:
        for text in (private, private.replace("\\", "/")):
            if text.lower().encode() in data or text.lower().encode("utf-16-le") in data:
                sys.exit(f"{path.name} has a path of this PC in it ({private}): not packed.")


def pack(binaries, config, tag):
    path = OUT / f"roguetrip-pc-{tag}-{config}.zip"
    files = [binaries / config / name for name in FILES[config]] + [runtime()]
    for file in files:
        check_private(file)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for file in files:
            z.write(file, file.name)
        disk = zipfile.ZipInfo("disk/")
        disk.external_attr = 0x10  # a folder
        z.writestr(disk, b"")
    print(f"{path.relative_to(ROOT)}  {path.stat().st_size / 1e6:.1f} MB")
    return path


def check_pushed():
    git("fetch", "origin")
    if git("status", "--porcelain"):
        sys.exit("There are changes that are not committed: the release would not match its tag.")
    if git("rev-parse", "HEAD") != git("rev-parse", "origin/main"):
        sys.exit("The last commit is not pushed to main: the release would not match its tag.")
    if git("ls-remote", "--tags", "origin", "refs/tags/" + tag_of(version())):
        sys.exit(f"{version()} is released already: change PORT_VERSION in CMakeLists.txt.")


def publish(title, tag, zips):
    gh = shutil.which("gh")
    if gh:
        run(gh, "release", "create", tag, *zips, "--repo", REPO, "--target", git("rev-parse", "HEAD"),
            "--title", title, "--notes-file", NOTES, "--prerelease")
        return
    query = urllib.parse.urlencode({"tag": tag, "target": "main", "title": title, "prerelease": 1,
                                    "body": NOTES.read_text(encoding="utf-8")})
    webbrowser.open(f"https://github.com/{REPO}/releases/new?{query}")
    os.startfile(OUT)
    print("gh is not installed: drop the two .zip files on the page that opened, and publish it there.")


def tag_of(name):
    return name.lower().replace(" ", "-").replace("(", "").replace(")", "")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--publish", action="store_true", help="make the GitHub release too")
    args = parser.parse_args()
    if args.publish:
        check_pushed()
    title, tag = version(), tag_of(version())
    binaries = build()
    zips = [pack(binaries, config, tag) for config in FILES]
    if args.publish:
        publish(title, tag, zips)


if __name__ == "__main__":
    main()
