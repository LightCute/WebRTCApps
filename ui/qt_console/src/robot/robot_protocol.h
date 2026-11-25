#ifndef QT_CONSOLE_ROBOT_PROTOCOL_H_
#define QT_CONSOLE_ROBOT_PROTOCOL_H_

#include <QJsonObject>
#include <QString>

// 机器人串口控制的 DataChannel JSON 信封。
// 请求：{"robot":{"v":1,"seq":N,"type":"move","x":..,"z":..}} / type=stop
// 回执：{"robot":{"v":1,"ack":N,"ok":bool,"serial":bool}}
// 事件：{"robot":{"v":1,"ev":"serial","open":bool,"path":"..","error":".."}}
namespace robot_protocol {

constexpr int kVersion = 1;
constexpr int kMaxAxis = 1000;

struct Message {
  bool valid = false;
  bool is_stop = false;
  int seq = 0;
  int x = 0;
  int z = 0;
};

// 不是 robot 信封时返回无效 Message。
Message ParseRequest(const QString& text);
QJsonObject ParseEnvelope(const QString& text);  // 返回 robot 对象
bool IsResponse(const QJsonObject& robot);       // 有 ack
bool IsEvent(const QJsonObject& robot);          // 有 ev

QJsonObject MakeMove(int seq, int x, int z);
QJsonObject MakeStop(int seq);
QJsonObject MakeAck(int ack, bool ok, bool serial);
QJsonObject MakeSerialEvent(bool open, const QString& path,
                            const QString& error);
QString ToText(const QJsonObject& robot);  // 包成 {"robot":...}

int ClampAxis(int value);

}  // namespace robot_protocol

#endif  // QT_CONSOLE_ROBOT_PROTOCOL_H_
