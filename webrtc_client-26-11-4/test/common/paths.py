"""测试用路径常量：全部由本文件位置推导，移动测试目录时无需改各测试。"""

from pathlib import Path

TEST_DIR = str(Path(__file__).resolve().parents[1])
PROJECT_DIR = str(Path(TEST_DIR).parent)
APPS_DIR = str(Path(PROJECT_DIR).parent)
SRC_DIR = str(Path(APPS_DIR).parent)

OUT_DIR = str(Path(SRC_DIR) / "out" / "webrtc_client_x64")
ENGINE = str(Path(OUT_DIR) / "webrtc_engine_main")
SHM_PROBE = str(Path(OUT_DIR) / "shm_probe")

SIGNAL_BIN = str(Path(APPS_DIR) / "signal_server_26_11_3" / "build" /
                 "signaling_server")
VIEWER = str(Path(APPS_DIR) / "ui" / "qt_shm_viewer" / "build" /
             "qt_shm_viewer")
VIEWER_SRC = str(Path(APPS_DIR) / "ui" / "qt_shm_viewer" / "src")
UI_CONSOLE = str(Path(APPS_DIR) / "ui" / "qt_console" / "build" / "qt_console")

ENV_FILE = str(Path(PROJECT_DIR) / ".env")
