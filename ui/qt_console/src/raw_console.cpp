#include "raw_console.h"

#include <QCompleter>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QStringListModel>

#include "command_registry.h"

RawConsole::RawConsole(QWidget* parent) : QWidget(parent) {
  auto* layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 6, 0);
  layout->setSpacing(6);

  mode_button_ = new QPushButton(QStringLiteral("JSON"), this);
  mode_button_->setObjectName(QStringLiteral("rawModeButton"));
  mode_button_->setFixedWidth(64);
  layout->addWidget(mode_button_);

  edit_ = new QLineEdit(this);
  edit_->setObjectName(QStringLiteral("rawConsoleEdit"));
  edit_->setPlaceholderText(
      QStringLiteral("call 42   /   {\"cmd\":\"get_video_status\"}"));
  layout->addWidget(edit_, 1);

  send_button_ = new QPushButton(QStringLiteral("发送"), this);
  send_button_->setObjectName(QStringLiteral("rawSendButton"));
  layout->addWidget(send_button_);

  QStringList names;
  for (const auto& spec : CommandRegistry::uiCommands()) names << spec.name;
  auto* completer_model = new QStringListModel(names, this);
  auto* completer = new QCompleter(completer_model, this);
  completer->setCaseSensitivity(Qt::CaseInsensitive);
  completer->setFilterMode(Qt::MatchStartsWith);
  edit_->setCompleter(completer);

  connect(edit_, &QLineEdit::returnPressed, this, &RawConsole::Submit);
  connect(send_button_, &QPushButton::clicked, this, &RawConsole::Submit);
  connect(mode_button_, &QPushButton::clicked, this, &RawConsole::ToggleMode);
  edit_->installEventFilter(this);
}

void RawConsole::setJsonEnabled(bool enabled) {
  json_enabled_ = enabled;
  if (!enabled) json_mode_ = false;
  mode_button_->setText(json_mode_ ? QStringLiteral("JSON")
                                   : QStringLiteral("文本"));
  mode_button_->setEnabled(enabled);
}

void RawConsole::setHistoryLimit(int limit) {
  if (limit > 0) history_limit_ = limit;
  while (history_.size() > history_limit_) history_.removeFirst();
}

void RawConsole::Submit() {
  const QString line = edit_->text().trimmed();
  if (line.isEmpty()) return;
  emit commandEntered(line, json_mode_);
  history_.append(line);
  while (history_.size() > history_limit_) history_.removeFirst();
  history_pos_ = -1;
  edit_->clear();
}

void RawConsole::ToggleMode() {
  if (!json_enabled_) return;
  json_mode_ = !json_mode_;
  mode_button_->setText(json_mode_ ? QStringLiteral("JSON")
                                   : QStringLiteral("文本"));
}

void RawConsole::RecallHistory(int delta) {
  if (history_.isEmpty()) return;
  if (delta < 0) {
    if (history_pos_ < 0) {
      history_pos_ = history_.size() - 1;
    } else if (history_pos_ > 0) {
      --history_pos_;
    }
  } else {
    if (history_pos_ < 0) return;
    ++history_pos_;
    if (history_pos_ >= history_.size()) {
      history_pos_ = -1;
      edit_->clear();
      return;
    }
  }
  edit_->setText(history_.at(history_pos_));
  edit_->setCursorPosition(edit_->text().size());
}

bool RawConsole::eventFilter(QObject* watched, QEvent* event) {
  if (watched == edit_ && event->type() == QEvent::KeyPress) {
    auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() == Qt::Key_Up) {
      RecallHistory(-1);
      return true;
    }
    if (key->key() == Qt::Key_Down) {
      RecallHistory(1);
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}
