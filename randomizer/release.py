"""Put this platform's package on GitHub as a test version, and later make it public.

    python -m randomizer.release --platform win64      (Windows PC)
    python -m randomizer.release --platform linux      (Linux PC, or the Linux package workflow's download)
    python -m randomizer.release --publish             everyone gets it
    python -m randomizer.release --withdraw            stop offering it
    add --dry-run to see what it would do

1. A new version always starts as a GitHub pre-release. Players' launchers skip
   those; a launcher with test updates on (Ctrl+click on its version) offers it.
2. The owner updates to it and tries it. Not good: fix, commit, build and upload
   again with --replace. The test launchers offer the new build of the same version.
3. Only once the owner says it's good: --publish. The files stay exactly the
   ones that were tested.

One release (tag = version.RELEASE, e.g. r3.3) holds both platforms, built from
the same commit. Each package goes up with its .sha256, which the launcher's
update check needs.

--withdraw makes a public version a pre-release again: nobody else is offered
it, and launchers that already have it go back to the version before by
themselves the next time they open (from the first version that knows this:
updater.py). --publish puts it back.

Needs the GitHub CLI logged in to the repo's account (`gh auth login`, or
GH_TOKEN set), and the package built first (randomizer/package.py).
"""

import argparse
import hashlib
import json
import re
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

from .updater import WITHDRAWN
from .version import RELEASE

ROOT = Path(__file__).resolve().parent.parent
REPO = "rayanisran/perfectdark-randomizer"
NAME, PACKAGE = "Perfect Dark Randomizer", "PerfectDark-Randomizer"
SUFFIX = {"win64": "win64.zip", "linux": "linux.tar.gz"}


def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True).stdout.strip()


def gh(*args):
    r = subprocess.run(["gh", *args, "--repo", REPO], cwd=ROOT, capture_output=True, text=True, encoding="utf-8")
    if r.returncode:
        raise SystemExit(r.stderr.strip() or "gh failed")
    return r.stdout.strip()


def release(tag):
    """The release on GitHub, or None."""
    r = subprocess.run(["gh", "release", "view", tag, "--repo", REPO, "--json", "name,isPrerelease,targetCommitish,assets"],
                       cwd=ROOT, capture_output=True, text=True, encoding="utf-8")
    if r.returncode == 0:
        return json.loads(r.stdout)
    if "not found" in r.stderr:
        return None
    raise SystemExit(r.stderr.strip() or "gh failed")


def changelog_notes(tag):
    """The CHANGELOG.md section for this release (without its heading)."""
    text = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    m = re.search(rf"^## \[?{re.escape(tag)}\]?[ (].*?$\n(.*?)(?=^## |\Z)", text, re.M | re.S)
    if not m:
        raise SystemExit(f"CHANGELOG.md has no section for {tag}: add one first")
    return m.group(1).strip() + "\n"


def built_from(pkg):
    """The commit in the package's build.txt."""
    def pick(names):
        return next((n for n in names if n.count("/") == 1 and n.endswith("/build.txt")), None)
    if pkg.suffix == ".zip":
        with zipfile.ZipFile(pkg) as z:
            n = pick(z.namelist())
            return z.read(n).decode().strip() if n else ""
    with tarfile.open(pkg) as t:
        n = pick(t.getnames())
        return t.extractfile(n).read().decode().strip() if n else ""


def upload(tag, platform, replace, dry):
    pkg = ROOT / "dist" / f"{PACKAGE}-{tag}-{SUFFIX[platform]}"
    if not pkg.exists():
        raise SystemExit(f"{pkg} not found: build it first (randomizer/package.py)")
    head = git("rev-parse", "HEAD")
    if built_from(pkg) != head:
        raise SystemExit(f"{pkg.name} was built from {built_from(pkg)[:14] or 'an unknown commit'}, this checkout is {head[:8]}: "
                         "build it again from a clean checkout")
    if not git("branch", "-r", "--contains", head):
        raise SystemExit(f"{head[:8]} isn't on GitHub yet: push it first")
    digest = hashlib.sha256(pkg.read_bytes()).hexdigest()
    sha = pkg.with_name(pkg.name + ".sha256")
    sha.write_text(f"{digest}  {pkg.name}\n", encoding="utf-8", newline="\n")
    files = [str(pkg), str(sha)]

    rel = release(tag)
    if rel and not rel["isPrerelease"]:
        raise SystemExit(f"{tag} is already public and its files don't change: raise RELEASE in version.py")
    if rel and rel["name"].endswith(WITHDRAWN):   # players still on it have to be able to go back
        raise SystemExit(f"{tag} was withdrawn: fix it as the next version (RELEASE in version.py)")
    other = rel and rel["targetCommitish"] != head
    if other and not replace:
        raise SystemExit(f"the test version {tag} on GitHub is {rel['targetCommitish'][:8]}, this checkout is {head[:8]}: "
                         "--replace takes it down and puts this build up")
    if rel and not other:
        print(f"adding {pkg.name} to the test version {tag}")
        if not dry:
            gh("release", "upload", tag, *files, "--clobber")
    else:
        notes = changelog_notes(tag)
        print(f"{'replacing' if other else 'creating'} the test version {tag} at {head[:8]} with {pkg.name}")
        if not dry:
            if other:
                gh("release", "delete", tag, "--yes", "--cleanup-tag")
            gh("release", "create", tag, *files, "--target", head, "--title", f"{NAME} {tag}",
               "--notes", notes, "--prerelease")
    print(f"  sha256 {digest}\nPlayers don't get it until --publish, once the owner has tried it and says it's good.")


def publish(tag, dry):
    rel = release(tag)
    if rel is None:
        raise SystemExit(f"{tag} isn't on GitHub: it has to be a test version first")
    if not rel["isPrerelease"]:
        raise SystemExit(f"{tag} is already public")
    assets = {a["name"]: a for a in rel["assets"]}
    pkgs = [f"{PACKAGE}-{tag}-{s}" for s in SUFFIX.values()]
    missing = [n for p in pkgs for n in (p, p + ".sha256") if n not in assets]
    if missing:
        raise SystemExit("not complete yet, missing: " + ", ".join(missing))
    if not any(assets[p]["downloadCount"] for p in pkgs):
        raise SystemExit(f"nobody has downloaded {tag} yet, so nobody has tried it")
    print(f"{tag} ({rel['targetCommitish'][:8]}) goes to everyone")
    if not dry:
        gh("release", "edit", tag, "--prerelease=false", "--latest", "--title", f"{NAME} {tag}")


def withdraw(tag, dry):
    rel = release(tag)
    if rel is None or rel["isPrerelease"]:
        raise SystemExit(f"{tag} isn't public")
    print(f"{tag} is no longer offered, and launchers that have it go back to the version before")
    if not dry:
        gh("release", "edit", tag, "--prerelease", "--title", f"{NAME} {tag} {WITHDRAWN}")


def main():
    ap = argparse.ArgumentParser(prog="randomizer.release", description=__doc__.splitlines()[0])
    what = ap.add_mutually_exclusive_group(required=True)
    what.add_argument("--platform", choices=sorted(SUFFIX), help="upload this package as a test version")
    what.add_argument("--publish", action="store_true", help="make the tested version public")
    what.add_argument("--withdraw", action="store_true", help="pull a public version: players go back to the one before")
    ap.add_argument("--replace", action="store_true", help="with --platform: take down an older build of this test version")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()
    if not re.fullmatch(r"r\d+(\.\d+)?", RELEASE):
        raise SystemExit(f"version.py says {RELEASE}: name it like the release it will be (r7.4), it starts as a test version anyway")
    if args.dry_run:
        print("dry run, nothing changes:")
    if args.publish:
        publish(RELEASE, args.dry_run)
    elif args.withdraw:
        withdraw(RELEASE, args.dry_run)
    else:
        upload(RELEASE, args.platform, args.replace, args.dry_run)


if __name__ == "__main__":
    main()
