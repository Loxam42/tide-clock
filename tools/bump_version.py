#!/usr/bin/env python3
"""
Automatic patch-version bump for FW_VERSION in include/config.h.

Triggered by .git/hooks/pre-commit on every new commit:
- Skips when SKIP_VERSION_BUMP=1 is set in the environment.
- Skips when include/config.h already has a different FW_VERSION than HEAD
  (so manual minor/major/patch bumps are never double-bumped).
- Otherwise increments the patch number (major.minor.patch -> major.minor.(patch+1)),
  preserves exact file line endings, and stages include/config.h.
"""

from pathlib import Path
import os
import re
import subprocess
import sys

CONFIG_REL = "include/config.h"
VER_PATTERN = re.compile(rb'(#define\s+FW_VERSION\s+")(\d+)\.(\d+)\.(\d+)(")')


def main() -> int:
    if os.environ.get("SKIP_VERSION_BUMP") == "1":
        return 0

    try:
        repo_root = Path(
            subprocess.check_output(
                ["git", "rev-parse", "--show-toplevel"],
                stderr=subprocess.DEVNULL,
                text=True,
            ).strip()
        )
    except Exception:
        return 0

    config_path = repo_root / CONFIG_REL
    if not config_path.is_file():
        return 0

    raw = config_path.read_bytes()
    m_work = VER_PATTERN.search(raw)
    if not m_work:
        return 0

    work_ver = tuple(int(m_work.group(i)) for i in (2, 3, 4))

    try:
        head_raw = subprocess.check_output(
            ["git", "show", f"HEAD:{CONFIG_REL}"],
            cwd=repo_root,
            stderr=subprocess.DEVNULL,
        )
    except subprocess.CalledProcessError:
        # Initial commit or file not yet in HEAD
        return 0

    m_head = VER_PATTERN.search(head_raw)
    if not m_head:
        return 0

    head_ver = tuple(int(m_head.group(i)) for i in (2, 3, 4))
    if work_ver != head_ver:
        # Already bumped manually in working tree; don't double-bump
        return 0

    new_ver = (work_ver[0], work_ver[1], work_ver[2] + 1)
    old_str = f"{work_ver[0]}.{work_ver[1]}.{work_ver[2]}"
    new_str = f"{new_ver[0]}.{new_ver[1]}.{new_ver[2]}"

    new_raw = (
        raw[: m_work.start()]
        + m_work.group(1)
        + new_str.encode("ascii")
        + m_work.group(5)
        + raw[m_work.end() :]
    )
    config_path.write_bytes(new_raw)

    subprocess.check_call(["git", "add", CONFIG_REL], cwd=repo_root)
    print(f"[bump_version] FW_VERSION: {old_str} -> {new_str}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
