#!/usr/bin/env python3
"""UI 黑盒：日志栏 / 配置页 的收起展开。

1. PC 普通模式：默认都展开；点按钮可收起/展开，快照字段同步；
2. --compact（板卡 1024x600）：默认两个都收起（视频满屏），点按钮可展开。
"""

import os
import sys
import tempfile

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)

from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9923


def ui_field(state, key):
    return state.get("ui", {}).get(key)


def run_ui(name, sock, server, extra, script, timeout=30):
    ui = UiProcess(name, sock, server=server, auto_connect=True,
                   extra_args=extra, exit_after_ms=25000,
                   env={"XDG_CONFIG_HOME": tempfile.mkdtemp()})
    ui.start(script)
    rc = ui.wait(timeout)
    return ui, rc


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_panes_toggle")
    a = cluster.daemon("a")
    try:
        cluster.register(a, "panes_a")

        # 1) 普通模式：默认展开 → 收起 → 展开
        ui, rc = run_ui(
            "panes_normal", a.sock, cluster.server_arg(), ["--no-compact"],
            ["wait 1200",
             "dumpstate %s" % "/tmp/wc_panes_s0.json",
             "click toggleLogPane",
             "wait 400",
             "dumpstate %s" % "/tmp/wc_panes_s1.json",
             "click toggleTabsPane",
             "wait 400",
             "dumpstate %s" % "/tmp/wc_panes_s2.json",
             "click toggleLogPane",
             "click toggleTabsPane",
             "wait 400",
             "dumpstate %s" % "/tmp/wc_panes_s3.json",
             "exit 0"])
        checker.check("普通 UI 退出", rc in (0, 5), "rc=%s" % rc)
        s0 = ui.read_json("/tmp/wc_panes_s0.json")
        s1 = ui.read_json("/tmp/wc_panes_s1.json")
        s2 = ui.read_json("/tmp/wc_panes_s2.json")
        s3 = ui.read_json("/tmp/wc_panes_s3.json")
        checker.check("普通 默认都展开",
                      ui_field(s0, "logVisible") is True and
                      ui_field(s0, "tabsVisible") is True, str(s0.get("ui")))
        checker.check("普通 收日志",
                      ui_field(s1, "logVisible") is False and
                      ui_field(s1, "tabsVisible") is True, str(s1.get("ui")))
        checker.check("普通 收配置",
                      ui_field(s2, "logVisible") is False and
                      ui_field(s2, "tabsVisible") is False, str(s2.get("ui")))
        checker.check("普通 恢复展开",
                      ui_field(s3, "logVisible") is True and
                      ui_field(s3, "tabsVisible") is True, str(s3.get("ui")))

        # 2) 紧凑模式：默认都收起 → 展开
        ui2, rc2 = run_ui(
            "panes_compact", a.sock, cluster.server_arg(), ["--compact"],
            ["wait 1200",
             "dumpstate %s" % "/tmp/wc_panes_c0.json",
             "click toggleLogPane",
             "click toggleTabsPane",
             "wait 500",
             "dumpstate %s" % "/tmp/wc_panes_c1.json",
             "exit 0"])
        checker.check("紧凑 UI 退出", rc2 in (0, 5), "rc=%s" % rc2)
        c0 = ui2.read_json("/tmp/wc_panes_c0.json")
        c1 = ui2.read_json("/tmp/wc_panes_c1.json")
        checker.check("紧凑 默认都收起",
                      ui_field(c0, "compact") is True and
                      ui_field(c0, "logVisible") is False and
                      ui_field(c0, "tabsVisible") is False,
                      str(c0.get("ui")))
        checker.check("紧凑 展开后可见",
                      ui_field(c1, "logVisible") is True and
                      ui_field(c1, "tabsVisible") is True, str(c1.get("ui")))
        sw = ui_field(c1, "screenWidth") or 0
        sh = ui_field(c1, "screenHeight") or 0
        checker.check("紧凑 窗口不超屏",
                      ui_field(c1, "windowWidth") <= sw and
                      ui_field(c1, "windowHeight") <= sh,
                      "win %sx%s screen %sx%s" %
                      (ui_field(c1, "windowWidth"),
                       ui_field(c1, "windowHeight"), sw, sh))
    finally:
        cluster.stop()
    checker.finish()


if __name__ == "__main__":
    main()
