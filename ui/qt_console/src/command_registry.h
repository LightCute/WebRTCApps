#ifndef QT_CONSOLE_COMMAND_REGISTRY_H_
#define QT_CONSOLE_COMMAND_REGISTRY_H_

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

struct CommandSpec;

struct UiCommandSpec {
  QString name;
  QString group;  // call / video / audio / diag
  QString label;  // 中文展示名
  QString usage;
};

// 共享参数表（后端 command_spec.h）之上的 UI 封装：
// 命令行解析、位参映射、JSON/文本两种编码。
class CommandRegistry {
 public:
  static const QVector<UiCommandSpec>& uiCommands();
  static const CommandSpec* backendSpec(const QString& name);

  // 命令行 → (cmd, 位参)。自由文本参数取剩余整行并 trim 首尾。
  static bool parseLine(const QString& line, QString* cmd, QStringList* args,
                        QString* error);

  // 位参 → 具名参数（按共享表顺序，类型转换 + 校验）。
  static bool argsToParams(const QString& cmd, const QStringList& args,
                           QVariantMap* params, QString* error);

  // 具名参数 → JSON 对象（id 为负数时省略）。
  static bool encodeJson(const QString& cmd, const QVariantMap& params, int id,
                         QJsonObject* out, QString* error);

  // 具名参数 → 文本命令行（参数按共享表顺序，自由文本放最后）。
  static bool encodeText(const QString& cmd, const QVariantMap& params,
                         QString* out, QString* error);
};

#endif  // QT_CONSOLE_COMMAND_REGISTRY_H_
