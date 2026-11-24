"""测试用路径常量：默认由本文件位置推导；可用 WC_* 环境变量覆盖。

板卡上直接跑同一套测试时用：
  WC_OUT_DIR=/home/elf/wc_app
  WC_ENGINE=/home/elf/wc_app/webrtc_engine_main
  WC_SHM_PROBE=/home/elf/wc_app/shm_probe
  WC_UI_CONSOLE=/home/elf/wc_app/qt_console
  WC_VIEWER=/home/elf/wc_app/qt_shm_viewer
  WC_ENV_FILE=/home/elf/wc_app/.env
  WC_SIGNAL_BIN=/home/elf/wc_app/signaling_server   （可选）
"""

import os

from pathlib import Path

TEST_DIR = str(Path(__file__).resolve().parents[1])
PROJECT_DIR = str(Path(TEST_DIR).parent)
APPS_DIR = str(Path(PROJECT_DIR).parent)
SRC_DIR = str(Path(APPS_DIR).parent)


def _env(name, default):
    value = os.environ.get(name)
    return value if value else default


OUT_DIR = _env("WC_OUT_DIR", str(Path(SRC_DIR) / "out" / "webrtc_client_x64"))
ENGINE = _env("WC_ENGINE", str(Path(OUT_DIR) / "webrtc_engine_main"))
SHM_PROBE = _env("WC_SHM_PROBE", str(Path(OUT_DIR) / "shm_probe"))

SIGNAL_BIN = _env("WC_SIGNAL_BIN",
                  str(Path(APPS_DIR) / "signal_server_26_11_3" / "build" /
                      "signaling_server"))
VIEWER = _env("WC_VIEWER",
              str(Path(APPS_DIR) / "ui" / "qt_shm_viewer" / "build" /
                  "qt_shm_viewer"))
VIEWER_SRC = _env("WC_VIEWER_SRC",
                  str(Path(APPS_DIR) / "ui" / "qt_shm_viewer" / "src"))
UI_CONSOLE = _env("WC_UI_CONSOLE",
                  str(Path(APPS_DIR) / "ui" / "qt_console" / "build" /
                      "qt_console"))

ENV_FILE = _env("WC_ENV_FILE", str(Path(PROJECT_DIR) / ".env"))
