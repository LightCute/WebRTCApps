"""控件黑盒断言工具：拼脚本 + 解析 SOFTFAIL + 校验命令日志。

依赖 ScriptRunner 的 `softexpect`：断失败时输出
`SOFTFAIL line=N path=... op=... value=...` 并继续执行，脚本最终退出码 5。
一套脚本可覆盖整个面板，失败不会中断后续控件。
"""

import os


def make_cluster(port):
    """本地 Cluster 或 PC↔板卡 CrossCluster（WC_UI_CROSS=1）。"""
    if os.environ.get("WC_UI_CROSS"):
        from ui.common.cross_fixture import CrossCluster
        return CrossCluster(port, os.environ.get("WC_TRANSPORT", "relay"))
    from ui.common.ui_fixture import Cluster
    return Cluster(port)


def wait(ms):
    return "wait %d" % ms


def click(name):
    return "click %s" % name


def set_text(name, value):
    return "set %s %s" % (name, value)


def select(name, value):
    return "select %s %s" % (name, value)


def slider(name, value):
    return "slider %s %d" % (name, value)


def check(name, on):
    return "check %s %s" % (name, "on" if on else "off")


def tab(index):
    return "tab %d" % index


def expect(path, op, value):
    return "expect state.%s %s %s" % (path, op, value)


def sexpect(path, op, value):
    return "softexpect state.%s %s %s" % (path, op, value)


def cmdtext(line):
    return "cmdtext %s" % line


def softfails(ui):
    """读取 UI stdout 里的 SOFTFAIL 行。"""
    path = getattr(ui, "stdout_path", "")
    if not path or not os.path.exists(path):
        return []
    with open(path, errors="replace") as f:
        return [line.strip() for line in f if line.startswith("SOFTFAIL")]


def check_softfails(checker, tag, ui):
    fails = softfails(ui)
    checker.check("%s 软断言" % tag, not fails,
                  "; ".join(fails[:4]))
    return fails


def command_entries(ui):
    try:
        return ui.commands()
    except Exception:
        return []


def has_command(ui, cmd, params=None):
    return ui.has_command(cmd, params)


def command_count(ui, cmd):
    return len([e for e in command_entries(ui) if e.get("cmd") == cmd])


def last_entry(ui):
    entries = command_entries(ui)
    return entries[-1] if entries else {}


def commands_after(ui, index):
    return command_entries(ui)[index:]


def assert_command_once(checker, ui, tag, cmd, params=None):
    entries = [e for e in command_entries(ui) if e.get("cmd") == cmd]
    if params is not None:
        entries = [
            e for e in entries
            if all((e.get("params") or {}).get(k) == v
                   for k, v in params.items())
        ]
    checker.check("%s 命令 %s" % (tag, cmd), len(entries) == 1,
                  "count=%d entries=%s" % (len(entries),
                                           entries[-2:] if entries else []))


def assert_no_command(checker, ui, tag, cmd):
    checker.check("%s 不应发 %s" % (tag, cmd), not has_command(ui, cmd))
