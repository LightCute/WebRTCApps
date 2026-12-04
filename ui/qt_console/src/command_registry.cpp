#include "command_registry.h"

#include <QRegularExpression>
#include <QSet>

#include "ipc/command_spec.h"

namespace {

const CommandSpec* FindSpec(const QString& name) {
  for (const auto& spec : CommandTable()) {
    if (name == QString::fromUtf8(spec.name)) return &spec;
  }
  return nullptr;
}

bool IsKnownParam(const CommandSpec& spec, const QString& key) {
  for (const auto& p : spec.params) {
    if (key == QString::fromUtf8(p.key)) return true;
  }
  return false;
}

bool IsEnumValue(const ParamSpec& p, const QString& value) {
  for (const char* const* e = p.enum_values; e != nullptr && *e != nullptr;
       ++e) {
    if (value == QString::fromUtf8(*e)) return true;
  }
  return false;
}

bool IsOnOffString(const QString& s, bool* out) {
  if (s == "on" || s == "true") {
    *out = true;
    return true;
  }
  if (s == "off" || s == "false") {
    *out = false;
    return true;
  }
  return false;
}

bool OnOffValue(const QVariant& v, bool* out) {
  if (v.type() == QVariant::Bool) {
    *out = v.toBool();
    return true;
  }
  if (v.type() == QVariant::String) {
    return IsOnOffString(v.toString(), out);
  }
  return false;
}

bool ValidateValue(const ParamSpec& p, const QVariant& v, QString* error) {
  const QString key = QString::fromUtf8(p.key);
  switch (p.type) {
    case ParamType::kString:
      if (v.type() != QVariant::String) {
        *error = QStringLiteral("参数 %1 必须是字符串").arg(key);
        return false;
      }
      return true;
    case ParamType::kInt: {
      bool ok = false;
      v.toLongLong(&ok);
      if (!ok || (v.type() != QVariant::Int && v.type() != QVariant::LongLong &&
                  v.type() != QVariant::UInt &&
                  v.type() != QVariant::ULongLong)) {
        *error = QStringLiteral("参数 %1 必须是整数").arg(key);
        return false;
      }
      return true;
    }
    case ParamType::kOnOff: {
      bool unused = false;
      if (!OnOffValue(v, &unused)) {
        *error = QStringLiteral("参数 %1 必须是 true/false 或 on/off").arg(key);
        return false;
      }
      return true;
    }
    case ParamType::kEnum:
      if (v.type() != QVariant::String ||
          !IsEnumValue(p, v.toString())) {
        *error = QStringLiteral("参数 %1 取值非法").arg(key);
        return false;
      }
      return true;
  }
  return false;
}

bool ValidateParams(const CommandSpec& spec, const QVariantMap& params,
                    QString* error) {
  for (const auto& p : spec.params) {
    const QString key = QString::fromUtf8(p.key);
    if (!params.contains(key)) {
      if (p.required) {
        *error = QStringLiteral("缺少参数 %1").arg(key);
        return false;
      }
      continue;
    }
    if (!ValidateValue(p, params.value(key), error)) return false;
  }
  for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
    if (!IsKnownParam(spec, it.key())) {
      *error = QStringLiteral("未知参数 %1").arg(it.key());
      return false;
    }
  }
  if (QString::fromUtf8(spec.name) == "register" && params.contains("port") &&
      !params.contains("server")) {
    *error = QStringLiteral("参数 port 需要同时提供 server");
    return false;
  }
  return true;
}

QString ValueToArg(const ParamSpec& p, const QVariant& v) {
  if (p.type == ParamType::kOnOff) {
    bool on = false;
    OnOffValue(v, &on);
    return on ? QStringLiteral("on") : QStringLiteral("off");
  }
  return v.toString();
}

}  // namespace

const QVector<UiCommandSpec>& CommandRegistry::uiCommands() {
  static const QVector<UiCommandSpec> kCommands = {
      {"register", "call", "注册", "register <name> [ip] [port]"},
      {"signal_disconnect", "call", "断开信令", "signal_disconnect"},
      {"call", "call", "呼叫", "call <peer_id>"},
      {"leave", "call", "挂断", "leave"},
      {"get_roster", "call", "刷新名单", "get_roster"},
      {"get_ice_config", "call", "ICE 配置", "get_ice_config"},
      {"set_ice_transports", "call", "设置 ICE", "set_ice_transports <mode>"},
      {"switch_ice", "call", "切换 ICE", "switch_ice <mode>"},
      {"reconnect", "call", "重连", "reconnect"},
      {"peer_connection_status", "call", "连接状态", "peer_connection_status"},
      {"get_stats", "call", "连接统计", "get_stats"},
      {"data_channel_msg", "call", "数据通道消息", "data_channel_msg <text>"},
      {"signal_msg", "call", "信令消息", "signal_msg <peer_id> <text>"},

      {"video_on", "video", "开视频", "video_on"},
      {"video_off", "video", "关视频", "video_off"},
      {"get_video_status", "video", "视频状态", "get_video_status"},
      {"get_video_devices", "video", "视频设备", "get_video_devices"},
      {"set_video_device", "video", "选择视频设备", "set_video_device <id>"},
      {"get_video_device_capabilities", "video", "设备能力",
       "get_video_device_capabilities <id>"},
      {"set_video_profile", "video", "采集档位",
       "set_video_profile <w> <h> <fps>"},
      {"set_bitrate", "video", "码率", "set_bitrate <kbps>"},
      {"set_framerate", "video", "帧率", "set_framerate <fps>"},
      {"set_degradation", "video", "降级策略", "set_degradation <mode>"},
      {"set_pc_bitrate", "video", "传输码率约束",
       "set_pc_bitrate <min> <start> <max>"},
      {"set_jitter_min_delay", "video", "接收缓冲下限",
       "set_jitter_min_delay <ms>"},
      {"set_video_stats", "video", "视频统计",
       "set_video_stats <on|off> [interval_ms]"},
      {"request_keyframe", "video", "关键帧", "request_keyframe"},
      {"get_video_render", "video", "渲染通道",
       "get_video_render [remote|local]"},

      {"audio_on", "audio", "开音频", "audio_on"},
      {"audio_off", "audio", "关音频", "audio_off"},
      {"get_audio_devices", "audio", "录音设备", "get_audio_devices"},
      {"set_audio_device", "audio", "选择录音设备", "set_audio_device <id>"},
      {"get_audio_output_devices", "audio", "播放设备",
       "get_audio_output_devices"},
      {"set_audio_output_device", "audio", "选择播放设备",
       "set_audio_output_device <id|default>"},
      {"speaker_on", "audio", "开扬声器", "speaker_on"},
      {"speaker_off", "audio", "关扬声器", "speaker_off"},
      {"speaker_mute", "audio", "扬声器静音", "speaker_mute <on|off>"},
      {"get_audio_status", "audio", "音频状态", "get_audio_status"},
      {"get_audio_config", "audio", "音频配置", "get_audio_config"},
      {"set_audio_config", "audio", "音频参数",
       "set_audio_config <key> <value>"},
      {"set_audio_processing", "audio", "音频处理",
       "set_audio_processing <aec|ns|agc> <on|off>"},
      {"set_audio_stats", "audio", "音频统计",
       "set_audio_stats <on|off> [interval_ms]"},

      {"quit", "diag", "退出", "quit"},
  };
  return kCommands;
}

const CommandSpec* CommandRegistry::backendSpec(const QString& name) {
  return FindSpec(name);
}

bool CommandRegistry::parseLine(const QString& line, QString* cmd,
                                QStringList* args, QString* error) {
  const QString trimmed = line.trimmed();
  if (trimmed.isEmpty()) {
    *error = QStringLiteral("命令为空");
    return false;
  }
  if (trimmed.startsWith('{')) {
    *error = QStringLiteral("JSON 对象请按完整 JSON 发送");
    return false;
  }

  static const QRegularExpression kWhitespace("\\s");
  const int sep = trimmed.indexOf(kWhitespace);
  const QString name = sep < 0 ? trimmed : trimmed.left(sep);
  const QString rest = sep < 0 ? QString() : trimmed.mid(sep + 1).trimmed();

  args->clear();
  if (name == "data_channel_msg" || name == "set_audio_device" ||
      name == "set_audio_output_device") {
    args->append(rest);
  } else if (name == "signal_msg") {
    const int peer_sep = rest.indexOf(kWhitespace);
    const QString peer =
        peer_sep < 0 ? rest : rest.left(peer_sep);
    const QString text =
        peer_sep < 0 ? QString() : rest.mid(peer_sep + 1).trimmed();
    args->append(peer);
    args->append(text);
  } else {
    *args = rest.isEmpty()
                ? QStringList()
                : rest.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
  }
  *cmd = name;
  return true;
}

bool CommandRegistry::argsToParams(const QString& cmd, const QStringList& args,
                                   QVariantMap* params, QString* error) {
  const CommandSpec* spec = FindSpec(cmd);
  if (spec == nullptr) {
    *error = QStringLiteral("未知命令 %1").arg(cmd);
    return false;
  }
  if (args.size() > static_cast<int>(spec->params.size())) {
    *error = QStringLiteral("参数过多，%1 只需要 %2 个")
                 .arg(cmd)
                 .arg(spec->params.size());
    return false;
  }

  params->clear();
  for (size_t i = 0; i < spec->params.size(); ++i) {
    const ParamSpec& p = spec->params[i];
    const QString key = QString::fromUtf8(p.key);
    if (static_cast<int>(i) >= args.size()) {
      if (p.required) {
        *error = QStringLiteral("缺少参数 %1").arg(key);
        return false;
      }
      continue;
    }
    const QString text = args[static_cast<int>(i)];
    switch (p.type) {
      case ParamType::kString:
        (*params)[key] = text;
        break;
      case ParamType::kInt: {
        bool ok = false;
        const qlonglong value = text.toLongLong(&ok);
        if (!ok) {
          *error = QStringLiteral("参数 %1 必须是整数").arg(key);
          return false;
        }
        (*params)[key] = static_cast<int>(value);
        break;
      }
      case ParamType::kOnOff: {
        bool on = false;
        if (!IsOnOffString(text, &on)) {
          *error = QStringLiteral("参数 %1 必须是 on/off").arg(key);
          return false;
        }
        (*params)[key] = on;
        break;
      }
      case ParamType::kEnum:
        if (!IsEnumValue(p, text)) {
          *error = QStringLiteral("参数 %1 取值非法").arg(key);
          return false;
        }
        (*params)[key] = text;
        break;
    }
  }
  return true;
}

bool CommandRegistry::encodeJson(const QString& cmd, const QVariantMap& params,
                                 int id, QJsonObject* out, QString* error) {
  const CommandSpec* spec = FindSpec(cmd);
  if (spec == nullptr) {
    *error = QStringLiteral("未知命令 %1").arg(cmd);
    return false;
  }
  if (!ValidateParams(*spec, params, error)) return false;

  QJsonObject object;
  if (id >= 0) object["id"] = id;
  object["cmd"] = cmd;

  QJsonObject values;
  for (const auto& p : spec->params) {
    const QString key = QString::fromUtf8(p.key);
    if (!params.contains(key)) continue;
    const QVariant v = params.value(key);
    switch (p.type) {
      case ParamType::kString:
      case ParamType::kEnum:
        values[key] = v.toString();
        break;
      case ParamType::kInt:
        values[key] = static_cast<int>(v.toLongLong());
        break;
      case ParamType::kOnOff: {
        bool on = false;
        OnOffValue(v, &on);
        values[key] = on;
        break;
      }
    }
  }
  if (!values.isEmpty()) object["params"] = values;
  *out = object;
  return true;
}

bool CommandRegistry::encodeText(const QString& cmd, const QVariantMap& params,
                                 QString* out, QString* error) {
  const CommandSpec* spec = FindSpec(cmd);
  if (spec == nullptr) {
    *error = QStringLiteral("未知命令 %1").arg(cmd);
    return false;
  }
  if (!ValidateParams(*spec, params, error)) return false;

  QStringList parts;
  parts << cmd;
  for (const auto& p : spec->params) {
    const QString key = QString::fromUtf8(p.key);
    if (!params.contains(key)) continue;
    parts << ValueToArg(p, params.value(key));
  }
  *out = parts.join(' ');
  return true;
}
