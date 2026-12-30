"""This copy's release name, as on GitHub: rMAJOR or rMAJOR.MINOR.

- Major (r1 -> r2): a normal release. Race codes may change (LOGIC_VERSION),
  so everyone in a race needs the same major number.
- Minor (r1 -> r1.1): a hotfix that changes no race code and no save.
- A new version is a test version first: a GitHub pre-release under its final
  name, made public once it has been tried (release.py).

Bump it before building the next release: the launcher's update check
compares it with the newest release that has a package for its platform.
"""

import sys
from pathlib import Path

RELEASE = "r3.2"


def build_commit():
    """The commit this packaged copy was built from (package.py's build.txt), or ""."""
    if not getattr(sys, "frozen", False):
        return ""
    try:
        return (Path(sys.executable).parent / "build.txt").read_text(encoding="ascii").strip()
    except OSError:
        return ""
