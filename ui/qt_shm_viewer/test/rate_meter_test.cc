// RateMeter 纯逻辑单测（不依赖 Qt/WebRTC）。
#include <cmath>
#include <cstdio>

#include "rate_meter.h"

namespace {

bool Near(double actual, double expected, double eps = 0.5) {
  return std::fabs(actual - expected) <= eps;
}

int Fail(const char* what, double actual, double expected) {
  std::fprintf(stderr, "FAIL: %s actual=%.3f expected=%.3f\n", what, actual,
               expected);
  return 1;
}

}  // namespace

int main() {
  RateMeter m;

  // 相邻两样本 1s：30fps。
  m.Add(0, 0);
  m.Add(1000, 30);
  if (!Near(m.Rate(1000), 30.0)) {
    return Fail("1s window", m.Rate(1000), 30.0);
  }

  // 长间隔（5s）后恢复：不得用旧样本算出低 fps；先归零，随机恢复。
  m.Add(5000, 60);
  if (m.Rate(5000) > 0.01) {
    return Fail("gap reset", m.Rate(5000), 0.0);
  }
  m.Add(5033, 61);
  m.Add(5066, 62);
  if (!Near(m.Rate(5066), 30.3, 1.5)) {
    return Fail("resume rate", m.Rate(5066), 30.3);
  }

  // 稀疏 5fps：窗口内 200ms 间隔。
  m.Reset();
  m.Add(0, 0);
  m.Add(200, 1);
  m.Add(400, 2);
  if (!Near(m.Rate(400), 5.0, 0.2)) {
    return Fail("sparse 5fps", m.Rate(400), 5.0);
  }

  // 停流超过窗口：速率为 0。
  if (m.Rate(2000) > 0.01) {
    return Fail("decay to zero", m.Rate(2000), 0.0);
  }

  std::printf("rate meter test ok\n");
  return 0;
}
