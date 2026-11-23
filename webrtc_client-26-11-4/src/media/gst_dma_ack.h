#ifndef APPS_WEBRTC_CLIENT_MEDIA_GST_DMA_ACK_H_
#define APPS_WEBRTC_CLIENT_MEDIA_GST_DMA_ACK_H_

#include <pthread.h>
#include <cstdint>

namespace webrtc_media {

constexpr int kDmaSlots = 8;
constexpr int kMaxDmaConsumers = 4;

// Shared by the helper producer and all DMA-BUF consumers. Slot i is reusable
// only when every active consumer has acknowledged written_seq[i].
struct DmaAckBlock {
  pthread_mutex_t mtx;
  pthread_cond_t cv;

  uint32_t written_seq[kDmaSlots];  // seq of the last frame in each slot
  uint32_t r_idx[kMaxDmaConsumers]; // last seq consumed per consumer
  uint32_t consumer_mask;
  uint32_t latest_seq;
};

// Initialize a fresh control block in shared memory.
bool InitDmaAck(DmaAckBlock* ack);

// Register/unregister a consumer. Registration starts at the current latest
// sequence so old slots do not block the producer.
int RegisterDmaConsumer(DmaAckBlock* ack);
void UnregisterDmaConsumer(DmaAckBlock* ack, int consumer_id);

// Producer side: can this slot be overwritten?
bool DmaCanWrite(DmaAckBlock* ack, int slot);

// Producer side: publish a completed frame in a slot.
void DmaFinishWrite(DmaAckBlock* ack, int slot, uint32_t seq);

// Consumer side: mark a sequence as fully consumed.
void DmaAck(DmaAckBlock* ack, int consumer_id, uint32_t seq);

// 读取最新已发布序号。内部处理 robust mutex 的 EOWNERDEAD：
// producer 崩溃后 reader 仍能拿到有效值并继续走断线重连。
uint32_t DmaLatestSeq(DmaAckBlock* ack);

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_GST_DMA_ACK_H_
