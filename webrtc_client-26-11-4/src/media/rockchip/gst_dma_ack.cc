#include "media/gst_dma_ack.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <cerrno>
#include <cstring>

namespace webrtc_media {
namespace {

void Lock(DmaAckBlock* ack) {
  int rc = pthread_mutex_lock(&ack->mtx);
  if (rc == EOWNERDEAD) {
    pthread_mutex_consistent(&ack->mtx);
  }
}

void Unlock(DmaAckBlock* ack) {
  pthread_mutex_unlock(&ack->mtx);
}

}  // namespace

bool InitDmaAck(DmaAckBlock* ack) {
  if (!ack) return false;
  std::memset(ack, 0, sizeof(*ack));

  pthread_mutexattr_t ma;
  pthread_mutexattr_init(&ma);
  pthread_mutexattr_setpshared(&ma, PTHREAD_PROCESS_SHARED);
  pthread_mutexattr_setrobust(&ma, PTHREAD_MUTEX_ROBUST);
  if (pthread_mutex_init(&ack->mtx, &ma) != 0) {
    pthread_mutexattr_destroy(&ma);
    return false;
  }
  pthread_mutexattr_destroy(&ma);

  pthread_condattr_t ca;
  pthread_condattr_init(&ca);
  pthread_condattr_setpshared(&ca, PTHREAD_PROCESS_SHARED);
  if (pthread_cond_init(&ack->cv, &ca) != 0) {
    pthread_condattr_destroy(&ca);
    pthread_mutex_destroy(&ack->mtx);
    return false;
  }
  pthread_condattr_destroy(&ca);
  return true;
}

int RegisterDmaConsumer(DmaAckBlock* ack) {
  if (!ack) return -1;
  Lock(ack);
  int id = -1;
  for (int i = 0; i < kMaxDmaConsumers; ++i) {
    if (!(ack->consumer_mask & (1u << i))) {
      id = i;
      ack->consumer_mask |= (1u << i);
      ack->r_idx[i] = ack->latest_seq;
      break;
    }
  }
  Unlock(ack);
  return id;
}

void UnregisterDmaConsumer(DmaAckBlock* ack, int consumer_id) {
  if (!ack || consumer_id < 0 || consumer_id >= kMaxDmaConsumers) return;
  Lock(ack);
  ack->consumer_mask &= ~(1u << consumer_id);
  pthread_cond_broadcast(&ack->cv);
  Unlock(ack);
}

bool DmaCanWrite(DmaAckBlock* ack, int slot) {
  if (!ack || slot < 0 || slot >= kDmaSlots) return false;
  Lock(ack);
  bool ok = true;
  for (int i = 0; i < kMaxDmaConsumers; ++i) {
    if (!(ack->consumer_mask & (1u << i))) continue;
    if (ack->r_idx[i] < ack->written_seq[slot]) {
      ok = false;
      break;
    }
  }
  Unlock(ack);
  return ok;
}

void DmaFinishWrite(DmaAckBlock* ack, int slot, uint32_t seq) {
  if (!ack || slot < 0 || slot >= kDmaSlots) return;
  Lock(ack);
  ack->written_seq[slot] = seq;
  ack->latest_seq = seq;
  pthread_cond_broadcast(&ack->cv);
  Unlock(ack);
}

void DmaAck(DmaAckBlock* ack, int consumer_id, uint32_t seq) {
  if (!ack || consumer_id < 0 || consumer_id >= kMaxDmaConsumers) return;
  Lock(ack);
  if (seq > ack->r_idx[consumer_id]) {
    ack->r_idx[consumer_id] = seq;
  }
  pthread_cond_broadcast(&ack->cv);
  Unlock(ack);
}

uint32_t DmaLatestSeq(DmaAckBlock* ack) {
  if (!ack) return 0;
  Lock(ack);
  const uint32_t seq = ack->latest_seq;
  Unlock(ack);
  return seq;
}

}  // namespace webrtc_media

#pragma GCC diagnostic pop
