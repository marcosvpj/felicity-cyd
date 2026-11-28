# PlatformIO pre-build step: writes include/version.h with the git commit and
# build date, e.g. "72c2e8a (28/11)". A trailing "+" means the firmware sources
# had uncommitted changes. Generated here rather than with __DATE__, which only
# refreshes when its own translation unit happens to be recompiled.
import datetime
import os
import subprocess

Import("env")  # noqa: F821 -- provided by PlatformIO

project = env.subst("$PROJECT_DIR")  # noqa: F821


def git(*args):
    return subprocess.check_output(
        ("git",) + args, cwd=project, text=True, stderr=subprocess.DEVNULL
    ).strip()


try:
    commit = git("rev-parse", "--short=7", "HEAD")
    if git("status", "--porcelain", "--", "."):
        commit += "+"
except (OSError, subprocess.CalledProcessError):
    commit = "nogit"

version = "%s (%s)" % (commit, datetime.date.today().strftime("%d/%m"))
content = '#pragma once\n#define FW_VERSION "%s"\n' % version
path = os.path.join(project, "include", "version.h")

# Rewrite only on change, so an unchanged version does not force a rebuild.
old = None
if os.path.exists(path):
    with open(path) as f:
        old = f.read()
if content != old:
    with open(path, "w") as f:
        f.write(content)
print("Firmware version: " + version)
