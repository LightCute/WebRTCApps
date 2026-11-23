#include "media/gst_dma_ack.h"

#include <cstdio>

using namespace webrtc_media;

int main() {
  DmaAckBlock ack{};
  if (!InitDmaAck(&ack)) {
    std::printf("FAIL init\n");
    return 1;
  }
  const int c0 = RegisterDmaConsumer(&ack);
  const int c1 = RegisterDmaConsumer(&ack);
  if (c0 < 0 || c1 < 0 || c0 == c1) {
    std::printf("FAIL register c0=%d c1=%d\n", c0, c1);
    return 1;
  }
  for (int i = 0; i < kDmaSlots; ++i) {
    if (!DmaCanWrite(&ack, i)) {
      std::printf("FAIL initial slot %d\n", i);
      return 1;
    }
  }

  DmaFinishWrite(&ack, 0, 2);
  if (DmaCanWrite(&ack, 0)) {
    std::printf("FAIL slot0 reusable before ack\n");
    return 1;
  }
  DmaAck(&ack, c0, 2);
  if (DmaCanWrite(&ack, 0)) {
    std::printf("FAIL slot0 reusable with only c0 ack\n");
    return 1;
  }
  DmaAck(&ack, c1, 2);
  if (!DmaCanWrite(&ack, 0)) {
    std::printf("FAIL slot0 not reusable after both ack\n");
    return 1;
  }

  DmaFinishWrite(&ack, 0, 4);
  DmaAck(&ack, c0, 4);
  if (DmaCanWrite(&ack, 0)) {
    std::printf("FAIL slot0 reusable with c1 stale\n");
    return 1;
  }
  UnregisterDmaConsumer(&ack, c1);
  if (!DmaCanWrite(&ack, 0)) {
    std::printf("FAIL offline consumer still blocks\n");
    return 1;
  }

  DmaFinishWrite(&ack, 1, 6);
  DmaAck(&ack, c0, 6);
  if (!DmaCanWrite(&ack, 1)) {
    std::printf("FAIL slot1 not reusable after ack\n");
    return 1;
  }
  std::printf("PASS ack gating c0=%d c1=%d\n", c0, c1);
  return 0;
}
