#include "script_runner.h"

#include <cstdio>

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QWidget>

#include "app_state.h"
#include "backend_client.h"
#include "command_registry.h"

namespace {

QString FirstToken(const QString& line, QString* rest) {
  const int space = line.indexOf(QLatin1Char(' '));
  if (space < 0) {
    *rest = QString();
    return line;
  }
  *rest = line.mid(space + 1).trimmed();
  return line.left(space);
}

}  // namespace

ScriptRunner::ScriptRunner(BackendClient* backend, AppState* state,
                           QWidget* root, QObject* parent)
    : QObject(parent), backend_(backend), state_(state), root_(root) {}

bool ScriptRunner::load(const QString& path, QString* error) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    *error = QStringLiteral("无法打开脚本：%1").arg(path);
    return false;
  }
  lines_ = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
  index_ = 0;
  return true;
}

void ScriptRunner::start() {
  if (running_) return;
  running_ = true;
  index_ = 0;
  RunNext();
}

void ScriptRunner::Finish(int code) {
  if (!running_) return;
  running_ = false;
  // 软失败（softexpect）不中断脚本，但整体仍以非 0 退出，便于批量控件用例。
  if (code == 0 && soft_failures_ > 0) code = 5;
  emit finished(code);
}

bool ScriptRunner::SendLine(const QString& line) {
  if (line.startsWith(QLatin1Char('{'))) return backend_->sendText(line);
  QString cmd;
  QStringList args;
  QString error;
  if (!CommandRegistry::parseLine(line, &cmd, &args, &error)) return false;
  QVariantMap params;
  if (!CommandRegistry::argsToParams(cmd, args, &params, &error)) return false;
  return backend_->sendCommand(cmd, params);
}

void ScriptRunner::RunNext() {
  if (!running_) return;
  while (index_ < lines_.size()) {
    const QString raw = lines_.at(index_++).trimmed();
    if (raw.isEmpty() || raw.startsWith(QLatin1Char('#'))) continue;

    QString rest;
    const QString keyword = FirstToken(raw, &rest);
    if (keyword == "wait") {
      int ms = rest.toInt();
      if (ms < 0) ms = 0;
      QTimer::singleShot(ms, this, &ScriptRunner::RunNext);
      return;
    }
    if (keyword == "cmd" || keyword == "cmdtext") {
      const bool ok = keyword == "cmd" ? SendLine(rest) : backend_->sendText(rest);
      if (!ok) {
        Finish(2);
        return;
      }
      continue;
    }
    if (keyword == "closewindow") {
      // 触发 MainWindow::closeEvent（黑盒验证“关窗停 daemon”）。
      if (root_ != nullptr) root_->close();
      continue;
    }
    if (keyword == "screenshot") {
      if (rest.isEmpty() || !root_->grab().save(rest)) {
        Finish(4);
        return;
      }
      continue;
    }
    if (keyword == "click") {
      auto* widget = root_->findChild<QWidget*>(rest);
      if (widget == nullptr) {
        Finish(2);
        return;
      }
      if (auto* button = qobject_cast<QAbstractButton*>(widget)) {
        button->click();
      } else {
        const QPointF center(widget->width() / 2.0, widget->height() / 2.0);
        QMouseEvent press(QEvent::MouseButtonPress, center, Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(widget, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, center,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(widget, &release);
      }
      continue;
    }
    if (keyword == "set") {
      const int space = rest.indexOf(QLatin1Char(' '));
      const QString object_name = space < 0 ? rest : rest.left(space);
      const QString value = space < 0 ? QString() : rest.mid(space + 1);
      auto* widget = root_->findChild<QWidget*>(object_name);
      if (auto* edit = qobject_cast<QLineEdit*>(widget)) {
        edit->setText(value);
      } else if (auto* text = qobject_cast<QPlainTextEdit*>(widget)) {
        text->setPlainText(value);
      } else {
        Finish(2);
        return;
      }
      continue;
    }
    if (keyword == "keydown" || keyword == "keyup") {
      const QString name = rest.trimmed().toLower();
      int key = 0;
      if (name == "w") key = Qt::Key_W;
      else if (name == "a") key = Qt::Key_A;
      else if (name == "s") key = Qt::Key_S;
      else if (name == "d") key = Qt::Key_D;
      else if (name == "space") key = Qt::Key_Space;
      else {
        Finish(2);
        return;
      }
      QKeyEvent ev(keyword == "keydown" ? QEvent::KeyPress
                                        : QEvent::KeyRelease,
                   key, Qt::NoModifier, name);
      QApplication::sendEvent(root_->window(), &ev);
      continue;
    }
    if (keyword == "focusout") {
      QEvent ev(QEvent::WindowDeactivate);
      QApplication::sendEvent(root_->window(), &ev);
      continue;
    }
    if (keyword == "robotstop") {
      auto* button = root_->window()->findChild<QPushButton*>(
          QStringLiteral("robotStopButton"));
      if (button == nullptr) {
        Finish(2);
        return;
      }
      button->click();
      continue;
    }
    if (keyword == "select") {
      auto* widget = root_->findChild<QWidget*>(rest.section(' ', 0, 0));
      const QString value = rest.section(' ', 1).trimmed();
      if (auto* combo = qobject_cast<QComboBox*>(widget)) {
        int index = combo->findText(value);
        if (index < 0) index = combo->findData(value);
        if (index < 0) {
          for (int i = 0; i < combo->count(); ++i) {
            if (combo->itemText(i).contains(value, Qt::CaseInsensitive)) {
              index = i;
              break;
            }
          }
        }
        if (index < 0) {
          bool ok = false;
          const int numeric = value.toInt(&ok);
          if (ok) index = numeric;
        }
        if (index < 0) {
          Finish(2);
          return;
        }
        combo->setCurrentIndex(index);
      } else if (auto* list = qobject_cast<QListWidget*>(widget)) {
        int row = -1;
        for (int i = 0; i < list->count(); ++i) {
          auto* item = list->item(i);
          if (item->text() == value ||
              item->data(Qt::UserRole).toString() == value ||
              item->text().contains(value, Qt::CaseInsensitive)) {
            row = i;
            break;
          }
        }
        if (row < 0) {
          bool ok = false;
          const int numeric = value.toInt(&ok);
          if (ok) row = numeric;
        }
        if (row < 0 || row >= list->count()) {
          Finish(2);
          return;
        }
        list->setCurrentRow(row);
      } else {
        Finish(2);
        return;
      }
      continue;
    }
    if (keyword == "slider") {
      auto* widget = root_->findChild<QWidget*>(rest.section(' ', 0, 0));
      bool ok = false;
      const int value = rest.section(' ', 1).trimmed().toInt(&ok);
      if (!ok) {
        Finish(2);
        return;
      }
      if (auto* slider = qobject_cast<QSlider*>(widget)) {
        slider->setValue(value);
      } else if (auto* spin = qobject_cast<QSpinBox*>(widget)) {
        spin->setValue(value);
      } else {
        Finish(2);
        return;
      }
      continue;
    }
    if (keyword == "check") {
      auto* button = qobject_cast<QAbstractButton*>(
          root_->findChild<QWidget*>(rest.section(' ', 0, 0)));
      const QString value = rest.section(' ', 1).trimmed().toLower();
      if (button == nullptr) {
        Finish(2);
        return;
      }
      if (value == "on" || value == "true") {
        button->setChecked(true);
      } else if (value == "off" || value == "false") {
        button->setChecked(false);
      } else {
        Finish(2);
        return;
      }
      continue;
    }
    if (keyword == "dumpstate") {
      if (rest.isEmpty() || !dump_state_ || !dump_state_(rest)) {
        Finish(2);
        return;
      }
      continue;
    }
    if (keyword == "tab") {
      auto* tabs =
          root_->findChild<QTabWidget*>(QStringLiteral("tabWidget"));
      if (tabs == nullptr) {
        Finish(2);
        return;
      }
      tabs->setCurrentIndex(rest.toInt());
      continue;
    }
    if (keyword == "expect" || keyword == "softexpect") {
      const QStringList parts = rest.split(QRegularExpression("\\s+"),
                                           Qt::SkipEmptyParts);
      // 允许省略第三段：`expect path ==` 表示与空字符串比较。
      if (parts.size() < 2) {
        Finish(2);
        return;
      }
      expect_soft_ = (keyword == "softexpect");
      expect_path_ = parts.at(0);
      expect_op_ = parts.at(1);
      expect_value_ = parts.size() > 2
                          ? parts.mid(2).join(QLatin1Char(' '))
                          : QString();
      expect_timer_.start();
      PollExpect();
      return;
    }
    if (keyword == "exit") {
      Finish(rest.isEmpty() ? 0 : rest.toInt());
      return;
    }
    Finish(2);
    return;
  }
  Finish(0);
}

void ScriptRunner::PollExpect() {
  if (!running_) return;
  if (MatchesExpect(expect_path_, expect_op_, expect_value_)) {
    RunNext();
    return;
  }
  if (expect_timer_.elapsed() >= expect_timeout_ms_) {
    if (expect_soft_) {
      std::fprintf(stdout, "SOFTFAIL line=%d path=%s op=%s value=%s\n",
                   index_ - 1, qPrintable(expect_path_),
                   qPrintable(expect_op_), qPrintable(expect_value_));
      std::fflush(stdout);
      ++soft_failures_;
      RunNext();
      return;
    }
    Finish(3);
    return;
  }
  QTimer::singleShot(50, this, &ScriptRunner::PollExpect);
}

bool ScriptRunner::MatchesExpect(const QString& path, const QString& op,
                                 const QString& value) const {
  QString normalized = path;
  if (normalized.startsWith(QStringLiteral("state."))) {
    normalized = normalized.mid(6);
  }
  QJsonValue current =
      state_provider_ ? QJsonValue(state_provider_())
                      : QJsonValue(state_->snapshot());
  for (const QString& part :
       normalized.split(QLatin1Char('.'), Qt::SkipEmptyParts)) {
    if (current.isObject()) {
      current = current.toObject().value(part);
    } else if (current.isArray()) {
      bool ok = false;
      const int index = part.toInt(&ok);
      if (!ok || index < 0 || index >= current.toArray().size()) return false;
      current = current.toArray().at(index);
    } else {
      return false;
    }
  }
  if (current.isUndefined()) return false;

  QString actual;
  if (current.isBool()) {
    actual = current.toBool() ? QStringLiteral("true")
                              : QStringLiteral("false");
  } else if (current.isDouble()) {
    actual = QString::number(current.toDouble(), 'g', 12);
  } else {
    actual = current.toString();
  }
  const bool equal = actual == value;
  return op == QStringLiteral("==") ? equal : !equal;
}
