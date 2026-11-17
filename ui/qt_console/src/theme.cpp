#include "theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

namespace theme {

void Apply(QApplication* app) {
  if (app == nullptr) return;
  app->setStyle(QStyleFactory::create("Fusion"));

  QPalette p;
  p.setColor(QPalette::Window, kSurface0);
  p.setColor(QPalette::WindowText, kText);
  p.setColor(QPalette::Base, QColor(0x0B, 0x0E, 0x12));
  p.setColor(QPalette::AlternateBase, kSurface1);
  p.setColor(QPalette::Text, kText);
  p.setColor(QPalette::Button, kSurface2);
  p.setColor(QPalette::ButtonText, kText);
  p.setColor(QPalette::Highlight, kAccent);
  p.setColor(QPalette::HighlightedText, QColor(0x0B, 0x0E, 0x12));
  p.setColor(QPalette::ToolTipBase, kSurface2);
  p.setColor(QPalette::ToolTipText, kText);
  p.setColor(QPalette::PlaceholderText, kMuted);
  p.setColor(QPalette::Light, kOutline);
  p.setColor(QPalette::Mid, kOutline);
  p.setColor(QPalette::Dark, kSurface0);
  p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x5B, 0x66, 0x73));
  p.setColor(QPalette::Disabled, QPalette::ButtonText,
             QColor(0x5B, 0x66, 0x73));
  p.setColor(QPalette::Disabled, QPalette::WindowText,
             QColor(0x5B, 0x66, 0x73));
  app->setPalette(p);
}

}  // namespace theme
