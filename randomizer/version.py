"""This copy's release name, as on GitHub: rMAJOR or rMAJOR.MINOR.

- Major (r1 -> r2): a normal release. Race codes may change (LOGIC_VERSION),
  so everyone in a race needs the same major number.
- Minor (r1 -> r1.1): a hotfix that changes no race code and no save.
- Test version (r3-alpha): a pre-release, taken down once r3 is out.

Bump it before building the next release: the launcher's update check
compares it with the newest release that has a package for its platform.
"""

RELEASE = "r3.1-alpha"
