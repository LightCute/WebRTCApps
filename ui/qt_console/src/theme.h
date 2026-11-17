#ifndef QT_CONSOLE_THEME_H_
#define QT_CONSOLE_THEME_H_

#include <QColor>

class QApplication;

namespace theme {

// 起始 token（最终以截图评审调整）。
inline const QColor kSurface0(0x0F, 0x12, 0x16);
inline const QColor kSurface1(0x16, 0x1B, 0x22);
inline const QColor kSurface2(0x1D, 0x25, 0x2F);
inline const QColor kOutline(0x2B, 0x35, 0x42);
inline const QColor kText(0xE6, 0xED, 0xF3);
inline const QColor kMuted(0x8B, 0x98, 0xA5);
inline const QColor kAccent(0x4C, 0xC2, 0xFF);
inline const QColor kSuccess(0x3F, 0xB9, 0x50);
inline const QColor kWarning(0xD2, 0x99, 0x22);
inline const QColor kError(0xF8, 0x51, 0x49);

// Fusion 底座 + 深色调色板；QSS 在 main_window 内按 token 应用。
void Apply(QApplication* app);

}  // namespace theme

#endif  // QT_CONSOLE_THEME_H_
