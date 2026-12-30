#pragma once

// SPSC lock-free ring buffer.
//
// Exactly ONE producer thread may call push/try_push and exactly ONE consumer
// thread may call pop/try_pop. Blocking push/pop spin while full/empty.
//
// Why it needs no lock:
//  1. tail_ is written only by the producer, head_ only by the consumer, so
//     no two threads ever write the same variable.
//  2. Both indices are monotonic counters; full = tail - head >= Capacity and
//     empty = head == tail. Slot index = counter & (Capacity - 1). Requires a
//     power-of-two Capacity.
//  3. head_ and tail_ sit on separate cache lines (plus each thread's cached
//     copy of the peer index) to avoid false sharing.
//  4. Each thread caches the peer index locally and only reloads it with an
//     acquire load when the queue appears full or empty.
//
// Memory ordering:
//  producer: write slot, then tail_.store(release)  -> slot is ready
//  consumer: tail_.load(acquire), then read slot    -> sees slot data
//  consumer: read slot, then head_.store(release)   -> slot is free
//  producer: head_.load(acquire), then reuse slot   -> read has completed

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>

#include "order.hpp"

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define ME_CPU_RELAX() _mm_pause()
#elif defined(__aarch64__)
#define ME_CPU_RELAX() asm volatile("yield" ::: "memory")
#else
#define ME_CPU_RELAX() std::this_thread::yield()
#endif

template <std::size_t Capacity = 1024> class SpscRingBuffer {
  static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                "SpscRingBuffer: Capacity must be a power of two");
  static constexpr std::size_t kMask = Capacity - 1;

public:
  SpscRingBuffer() = default;
  SpscRingBuffer(const SpscRingBuffer &) = delete;
  SpscRingBuffer &operator=(const SpscRingBuffer &) = delete;

  // Diagnostics, read after the threads join.
  static inline std::atomic<std::uint64_t> g_yields{0};
  static inline std::atomic<std::uint64_t> g_full_waits{0};
  static inline std::atomic<std::uint64_t> g_empty_waits{0};

  static std::uint64_t fullWaits() noexcept {
    return g_full_waits.load(std::memory_order_relaxed);
  }
  static std::uint64_t emptyWaits() noexcept {
    return g_empty_waits.load(std::memory_order_relaxed);
  }

  // ---- producer thread only ------------------------------------------
  bool try_push(const Order &o) noexcept {
    const std::size_t t = tail_.load(std::memory_order_relaxed);
    if (t - cached_head_ >= Capacity) {                     // looks full
      cached_head_ = head_.load(std::memory_order_acquire); // refresh
      if (t - cached_head_ >= Capacity)
        return false; // really full
    }
    buf_[t & kMask] = o;
    tail_.store(t + 1, std::memory_order_release);
    return true;
  }

  void push(const Order &o) noexcept {
    if (try_push(o))
      return;
    g_full_waits.fetch_add(1, std::memory_order_relaxed);
    for (unsigned spins = 0; !try_push(o); ++spins)
      wait_hint(spins);
  }

  // ---- consumer thread only ------------------------------------------
  bool try_pop(Order &out) noexcept {
    const std::size_t h = head_.load(std::memory_order_relaxed);
    if (h == cached_tail_) { // looks empty
      cached_tail_ = tail_.load(std::memory_order_acquire); // refresh
      if (h == cached_tail_)
        return false; // really empty
    }
    out = buf_[h & kMask];
    head_.store(h + 1, std::memory_order_release);
    return true;
  }

  Order pop() noexcept {
    Order o;
    if (try_pop(o))
      return o;
    g_empty_waits.fetch_add(1, std::memory_order_relaxed);
    for (unsigned spins = 0; !try_pop(o); ++spins)
      wait_hint(spins);
    return o;
  }

  // Approximate; advisory only while the other thread is running.
  bool empty() const noexcept {
    return head_.load(std::memory_order_acquire) ==
           tail_.load(std::memory_order_acquire);
  }

  bool full() const noexcept {
    return tail_.load(std::memory_order_acquire) -
               head_.load(std::memory_order_acquire) >=
           Capacity;
  }

  static constexpr std::size_t capacity() noexcept { return Capacity; }

private:
  // Spin with a CPU relax hint; after many fruitless spins yield periodically
  // so we do not starve the peer when both threads share a core. Yielding once
  // per block avoids turning every iteration into a sched_yield storm.
  static void wait_hint(unsigned spins) noexcept {
    if (spins < 4096) {
      ME_CPU_RELAX();
      return;
    }
    if ((spins & 0xFFFu) == 0) {
      g_yields.fetch_add(1, std::memory_order_relaxed);
      std::this_thread::yield();
    } else {
      ME_CPU_RELAX();
    }
  }

  // Consumer-owned cache line.
  alignas(64) std::atomic<std::size_t> head_{0};
  std::size_t cached_tail_{0}; // consumer's local copy of tail_
  // Producer-owned cache line.
  alignas(64) std::atomic<std::size_t> tail_{0};
  std::size_t cached_head_{0}; // producer's local copy of head_
  // Data.
  alignas(64) Order buf_[Capacity]{};
};
