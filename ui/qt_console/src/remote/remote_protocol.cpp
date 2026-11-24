#include "remote_protocol.h"

#include <QJsonDocument>
#include <QSet>

namespace remote_protocol {

QJsonObject ParseEnvelope(const QString& text) {
  const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
  if (!doc.isObject()) return {};
  const QJsonObject root = doc.object();
  const QJsonValue rc = root.value(QStringLiteral("rc"));
  if (!rc.isObject()) return {};
  return rc.toObject();
}

bool IsRequest(const QJsonObject& rc) {
  return rc.value(QStringLiteral("op")).isString();
}

bool IsResponse(const QJsonObject& rc) {
  return rc.contains(QStringLiteral("id")) &&
         !rc.contains(QStringLiteral("op")) &&
         !rc.contains(QStringLiteral("ev"));
}

bool IsEvent(const QJsonObject& rc) {
  return rc.value(QStringLiteral("ev")).isString();
}

QString ToText(const QJsonObject& rc) {
  QJsonObject root;
  root[QStringLiteral("rc")] = rc;
  return QString::fromUtf8(
      QJsonDocument(root).toJson(QJsonDocument::Compact));
}

QJsonObject MakeRequest(int id, const QString& op,
                        const QJsonObject& params) {
  QJsonObject rc;
  rc[QStringLiteral("v")] = kVersion;
  rc[QStringLiteral("id")] = id;
  rc[QStringLiteral("op")] = op;
  if (!params.isEmpty()) rc[QStringLiteral("params")] = params;
  return rc;
}

QJsonObject MakeResponse(int id, bool ok) {
  QJsonObject rc;
  rc[QStringLiteral("v")] = kVersion;
  rc[QStringLiteral("id")] = id;
  rc[QStringLiteral("ok")] = ok;
  return rc;
}

QJsonObject MakeEvent(const QString& ev) {
  QJsonObject rc;
  rc[QStringLiteral("v")] = kVersion;
  rc[QStringLiteral("ev")] = ev;
  return rc;
}

bool IsKnownOp(const QString& op) {
  static const QSet<QString> kOps = {
      QStringLiteral("hello"),        QStringLiteral("list"),
      QStringLiteral("status"),       QStringLiteral("video.caps"),
      QStringLiteral("video.on"),     QStringLiteral("video.off"),
      QStringLiteral("video.device"), QStringLiteral("video.profile"),
      QStringLiteral("audio.on"),     QStringLiteral("audio.off"),
      QStringLiteral("audio.in"),     QStringLiteral("audio.out"),
      QStringLiteral("video.bitrate"), QStringLiteral("video.framerate"),
      QStringLiteral("video.degradation"), QStringLiteral("video.keyframe"),
      QStringLiteral("audio.volume"), QStringLiteral("audio.speaker_mute"),
      QStringLiteral("audio.mic_mute"), QStringLiteral("audio.speaker_power"),
      QStringLiteral("audio.processing"),
  };
  return kOps.contains(op);
}

QString OpToCommand(const QString& op) {
  if (op == QStringLiteral("list")) return QStringLiteral("remote_list");
  if (op == QStringLiteral("status")) return QStringLiteral("remote_status");
  if (op == QStringLiteral("video.caps")) {
    return QStringLiteral("remote_caps");
  }
  if (op == QStringLiteral("video.on")) {
    return QStringLiteral("remote_video_on");
  }
  if (op == QStringLiteral("video.off")) {
    return QStringLiteral("remote_video_off");
  }
  if (op == QStringLiteral("video.device")) {
    return QStringLiteral("remote_set_video_device");
  }
  if (op == QStringLiteral("video.profile")) {
    return QStringLiteral("remote_set_video_profile");
  }
  if (op == QStringLiteral("audio.on")) {
    return QStringLiteral("remote_audio_on");
  }
  if (op == QStringLiteral("audio.off")) {
    return QStringLiteral("remote_audio_off");
  }
  if (op == QStringLiteral("audio.in")) {
    return QStringLiteral("remote_set_audio_device");
  }
  if (op == QStringLiteral("audio.out")) {
    return QStringLiteral("remote_set_audio_output_device");
  }
  if (op == QStringLiteral("video.bitrate")) {
    return QStringLiteral("remote_video_set_bitrate");
  }
  if (op == QStringLiteral("video.framerate")) {
    return QStringLiteral("remote_video_set_framerate");
  }
  if (op == QStringLiteral("video.degradation")) {
    return QStringLiteral("remote_video_set_degradation");
  }
  if (op == QStringLiteral("video.keyframe")) {
    return QStringLiteral("remote_video_keyframe");
  }
  if (op == QStringLiteral("audio.volume")) {
    return QStringLiteral("remote_audio_set_volume");
  }
  if (op == QStringLiteral("audio.speaker_mute")) {
    return QStringLiteral("remote_audio_speaker_mute");
  }
  if (op == QStringLiteral("audio.mic_mute")) {
    return QStringLiteral("remote_audio_mic_mute");
  }
  if (op == QStringLiteral("audio.speaker_power")) {
    return QStringLiteral("remote_audio_speaker_power");
  }
  if (op == QStringLiteral("audio.processing")) {
    return QStringLiteral("remote_audio_processing");
  }
  if (op == QStringLiteral("hello")) return QStringLiteral("remote_hello");
  return op;
}

bool BuildParams(const QString& op, const QVariantMap& params,
                 QJsonObject* out, QString* error) {
  *out = QJsonObject();
  auto fail = [error](const QString& text) {
    if (error != nullptr) *error = text;
    return false;
  };

  if (op == QStringLiteral("video.caps") ||
      op == QStringLiteral("video.device") ||
      op == QStringLiteral("audio.in") || op == QStringLiteral("audio.out")) {
    const QString id = params.value(QStringLiteral("id")).toString();
    if (id.isEmpty()) return fail(QStringLiteral("缺少参数 id"));
    (*out)[QStringLiteral("id")] = id;
    return true;
  }
  if (op == QStringLiteral("video.profile")) {
    const int width = params.value(QStringLiteral("width")).toInt();
    const int height = params.value(QStringLiteral("height")).toInt();
    const int fps = params.value(QStringLiteral("fps")).toInt();
    if (width <= 0 || height <= 0 || fps <= 0) {
      return fail(QStringLiteral("档位参数必须是正整数"));
    }
    (*out)[QStringLiteral("width")] = width;
    (*out)[QStringLiteral("height")] = height;
    (*out)[QStringLiteral("fps")] = fps;
    return true;
  }
  if (op == QStringLiteral("video.bitrate")) {
    const int kbps = params.value(QStringLiteral("kbps")).toInt();
    if (kbps <= 0) return fail(QStringLiteral("码率必须是正整数"));
    (*out)[QStringLiteral("kbps")] = kbps;
    return true;
  }
  if (op == QStringLiteral("video.framerate")) {
    const int fps = params.value(QStringLiteral("fps")).toInt();
    if (fps <= 0 || fps > 120) {
      return fail(QStringLiteral("帧率必须在 1–120 之间"));
    }
    (*out)[QStringLiteral("fps")] = fps;
    return true;
  }
  if (op == QStringLiteral("video.degradation")) {
    const QString mode = params.value(QStringLiteral("mode")).toString();
    if (mode != QStringLiteral("maintain_resolution") &&
        mode != QStringLiteral("maintain_framerate") &&
        mode != QStringLiteral("balanced")) {
      return fail(QStringLiteral("降级策略取值非法"));
    }
    (*out)[QStringLiteral("mode")] = mode;
    return true;
  }
  if (op == QStringLiteral("audio.volume")) {
    const int percent = params.value(QStringLiteral("percent")).toInt();
    if (percent < 0 || percent > 100) {
      return fail(QStringLiteral("音量必须在 0–100 之间"));
    }
    (*out)[QStringLiteral("percent")] = percent;
    return true;
  }
  if (op == QStringLiteral("audio.speaker_mute") ||
      op == QStringLiteral("audio.mic_mute") ||
      op == QStringLiteral("audio.speaker_power")) {
    if (params.value(QStringLiteral("on")).type() != QVariant::Bool) {
      return fail(QStringLiteral("参数 on 必须是布尔值"));
    }
    (*out)[QStringLiteral("on")] =
        params.value(QStringLiteral("on")).toBool();
    return true;
  }
  if (op == QStringLiteral("audio.processing")) {
    const QString flag = params.value(QStringLiteral("flag")).toString();
    if (flag != QStringLiteral("aec") && flag != QStringLiteral("ns") &&
        flag != QStringLiteral("agc")) {
      return fail(QStringLiteral("音频处理项必须是 aec/ns/agc"));
    }
    if (params.value(QStringLiteral("on")).type() != QVariant::Bool) {
      return fail(QStringLiteral("参数 on 必须是布尔值"));
    }
    (*out)[QStringLiteral("flag")] = flag;
    (*out)[QStringLiteral("on")] = params.value(QStringLiteral("on")).toBool();
    return true;
  }
  if (op == QStringLiteral("hello") || op == QStringLiteral("list") ||
      op == QStringLiteral("status") || op == QStringLiteral("video.on") ||
      op == QStringLiteral("video.off") ||
      op == QStringLiteral("video.keyframe") ||
      op == QStringLiteral("audio.on") || op == QStringLiteral("audio.off")) {
    return true;
  }
  return fail(QStringLiteral("未知操作 %1").arg(op));
}

QJsonObject FlattenStatus(const QJsonObject& status) {
  QJsonObject out;
  for (auto it = status.constBegin(); it != status.constEnd(); ++it) {
    out.insert(it.key(), it.value());
  }
  return out;
}

}  // namespace remote_protocol
