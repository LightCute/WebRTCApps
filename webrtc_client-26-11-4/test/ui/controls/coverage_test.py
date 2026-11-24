#!/usr/bin/env python3
"""控件覆盖率校验：

1. 源码里所有 setObjectName 字面量必须归类为“业务控件”或“明确排除”；
2. 业务控件必须全部出现在源码里（防清单过期）；
3. 每个业务控件必须被对应面板的 controls_* 用例引用；
4. manifest 每条都要有 success 与 failure 定义。
"""

import os
import re
import sys

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)

from common.harness import fail  # noqa: E402
from ui.common import control_manifest as cm  # noqa: E402

PROJECT = os.path.dirname(_TEST_ROOT)
SRC_DIR = os.path.join(PROJECT, "..", "ui", "qt_console", "src")
CONTROL_DIR = os.path.dirname(os.path.abspath(__file__))
SUITES = {
    "connection": "controls_connection_test.py",
    "video": "controls_video_test.py",
    "audio": "controls_audio_test.py",
    "diagnostics": "controls_diagnostics_test.py",
    "remote": "controls_remote_test.py",
}
# 动态命名（VideoStage 的标签辅助函数）不在扫描范围。
PATTERN = re.compile(r'setObjectName\(QStringLiteral\("([A-Za-z0-9_]+)"\)\)')


def scan_names():
    names = set()
    for root, _dirs, files in os.walk(os.path.abspath(SRC_DIR)):
        for name in files:
            if not name.endswith(".cpp"):
                continue
            with open(os.path.join(root, name), errors="replace") as f:
                names.update(PATTERN.findall(f.read()))
    return names


def main():
    found = scan_names()
    business = cm.BUSINESS_CONTROLS
    excluded = cm.EXCLUDED_OBJECTS
    ok = True

    unclassified = sorted(found - business - excluded)
    if unclassified:
        print("FAIL 未分类控件:", unclassified)
        ok = False

    missing_in_src = sorted(business - found)
    if missing_in_src:
        print("FAIL 清单里有但源码找不到:", missing_in_src)
        ok = False

    stale = sorted(excluded & business)
    if stale:
        print("FAIL 同时出现在业务与排除:", stale)
        ok = False

    for entry in cm.CONTROLS:
        for key in ("name", "panel", "success", "failure"):
            if key not in entry:
                print("FAIL manifest 缺字段", entry)
                ok = False
        if entry.get("panel") not in SUITES:
            print("FAIL 未知 panel", entry)
            ok = False

    # 每个业务控件必须在对应面板用例里出现。
    for entry in cm.CONTROLS:
        suite = SUITES[entry["panel"]]
        path = os.path.join(CONTROL_DIR, suite)
        if not os.path.exists(path):
            print("FAIL 缺套件", suite)
            ok = False
            continue
        with open(path, errors="replace") as f:
            text = f.read()
        if entry["name"] not in text:
            print("FAIL 套件未引用控件 %s (%s)" % (entry["name"], suite))
            ok = False

    if not ok:
        fail("coverage failed")
    print("PASS coverage: 业务控件 %d，排除 %d，源码发现 %d" %
          (len(business), len(excluded), len(found)))


if __name__ == "__main__":
    main()
