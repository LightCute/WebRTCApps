#include "video_stage.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

QLabel* MakeText(const QString& text, const char* object_name) {
  auto* label = new QLabel(text);
  label->setObjectName(QString::fromLatin1(object_name));
  label->setAlignment(Qt::AlignCenter);
  label->setStyleSheet("QLabel { color:#8B98A5; }");
  return label;
}

}  // namespace

VideoStage::VideoStage(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("videoStage"));
  setMinimumSize(480, 270);
  setStyleSheet(
      "QWidget#videoStage { background:#0B0E12; border:1px solid #2B3542; }");
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(6);

  layout->addWidget(MakeText(QStringLiteral("REMOTE VIDEO"), "remoteTitle"),
                    0);
  remote_text_ = MakeText(
      QStringLiteral("未接入 —— 用 qt_shm_viewer 查看画面"), "remoteStageText");
  remote_text_->setWordWrap(true);
  layout->addWidget(remote_text_, 1);

  remote_name_ = MakeText(QString(), "remoteShmName");
  remote_name_->setStyleSheet("QLabel { color:#8B98A5; font-size:12px; }");
  remote_name_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(remote_name_, 0);

  auto* remote_row = new QHBoxLayout();
  remote_row->addStretch(1);
  remote_copy_ = new QPushButton(QStringLiteral("复制段名"), this);
  remote_copy_->setObjectName(QStringLiteral("remoteCopy"));
  remote_copy_->setVisible(false);
  remote_row->addWidget(remote_copy_);
  layout->addLayout(remote_row);

  auto* pip_row = new QHBoxLayout();
  pip_row->addStretch(1);
  auto* pip = new QWidget(this);
  auto* pip_layout = new QVBoxLayout(pip);
  pip_layout->setContentsMargins(4, 4, 4, 4);
  pip_layout->setSpacing(2);
  local_text_ = MakeText(QStringLiteral("LOCAL PiP"), "localPipText");
  local_name_ = MakeText(QString(), "localShmName");
  local_name_->setWordWrap(true);
  local_name_->setStyleSheet("QLabel { color:#8B98A5; font-size:11px; }");
  local_copy_ = new QPushButton(QStringLiteral("复制"), pip);
  local_copy_->setObjectName(QStringLiteral("localCopy"));
  local_copy_->setVisible(false);
  pip_layout->addWidget(local_text_);
  pip_layout->addWidget(local_name_);
  pip_layout->addWidget(local_copy_);
  pip->setMinimumSize(220, 120);
  pip->setMaximumSize(340, 190);
  pip->setStyleSheet(
      "QWidget { background:#0F1216; border:1px solid #2B3542; }");
  pip_row->addWidget(pip);
  layout->addLayout(pip_row);

  connect(remote_copy_, &QPushButton::clicked, this, [this] {
    emit copyRequested(remote_name_->text());
  });
  connect(local_copy_, &QPushButton::clicked, this, [this] {
    emit copyRequested(local_name_->text());
  });
}

void VideoStage::setRemoteChannel(const QString& shmName, bool ready) {
  remote_name_->setText(shmName);
  remote_text_->setText(ready ? QStringLiteral("已就绪")
                              : QStringLiteral("等待首帧"));
  remote_copy_->setVisible(!shmName.isEmpty());
}

void VideoStage::clearRemote() {
  remote_name_->clear();
  remote_text_->setText(
      QStringLiteral("未接入 —— 用 qt_shm_viewer 查看画面"));
  remote_copy_->setVisible(false);
}

void VideoStage::setLocalChannel(const QString& shmName, bool ready) {
  local_text_->setText(QStringLiteral("LOCAL"));
  local_name_->setText(shmName);
  local_copy_->setVisible(!shmName.isEmpty() && ready);
}

void VideoStage::clearLocal() {
  local_text_->setText(QStringLiteral("LOCAL PiP"));
  local_name_->clear();
  local_copy_->setVisible(false);
}

void VideoStage::setFrame(const QImage&) {
  // 预留接入点。
}
