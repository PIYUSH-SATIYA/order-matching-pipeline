#pragma once

// Fixed-capacity pool allocator for single-threaded hot paths.
//
// Allocates one aligned block of Capacity slots at construction. Free slots
// hold the next-free pointer in their first sizeof(void*) bytes (in-place
// free list), so allocate/deallocate are O(1) with no syscalls and no heap
// interaction. Callers control construction/destruction with placement new
// and explicit destructor calls.

#include <cstddef>
#include <cstdint>
#include <cstring>

template <typename T, std::size_t Capacity> class SlabAllocator {
  static_assert(Capacity > 0, "SlabAllocator: Capacity must be > 0");
  static_assert(
      sizeof(T) >= sizeof(void *),
      "SlabAllocator: sizeof(T) must hold an in-place free-list pointer");

  static constexpr std::size_t kSlotSize = sizeof(T);

public:
  // Builds the free list: slot 0 -> slot 1 -> ... -> nullptr.
  SlabAllocator() noexcept {
    for (std::size_t i = 0; i + 1 < Capacity; ++i) {
      void *next = slotPtr(i + 1);
      std::memcpy(slotPtr(i), &next, sizeof(void *));
    }
    void *null_next = nullptr;
    std::memcpy(slotPtr(Capacity - 1), &null_next, sizeof(void *));
    free_head_ = slotPtr(0);
    free_count_ = Capacity;
  }

  ~SlabAllocator() noexcept {
#ifndef NDEBUG
    // Poison storage in debug builds so use-after-free is visible.
    std::memset(pool_, 0xCD, sizeof(pool_));
    free_head_ = nullptr;
    free_count_ = 0;
#endif
  }

  SlabAllocator(const SlabAllocator &) = delete;
  SlabAllocator &operator=(const SlabAllocator &) = delete;
  SlabAllocator(SlabAllocator &&) = delete;
  SlabAllocator &operator=(SlabAllocator &&) = delete;

  // Returns raw storage for one T, or nullptr if the pool is exhausted.
  [[nodiscard]] T *allocate() noexcept {
    if (free_head_ == nullptr)
      return nullptr;

    void *slot = free_head_;
    void *next = nullptr;
    std::memcpy(&next, slot, sizeof(void *));
    free_head_ = next;
    --free_count_;

    live_[slotIndex(slot)] = true;
    return reinterpret_cast<T *>(slot);
  }

  // Returns a live slot to the pool. Rejects null, foreign, misaligned,
  // mid-slot, and already-freed pointers without changing allocator state.
  [[nodiscard]] bool deallocate(T *ptr) noexcept {
    if (!owns(ptr))
      return false;
    const std::size_t index = slotIndex(ptr);
    if (!live_[index])
      return false;

    void *raw = static_cast<void *>(ptr);
    std::memcpy(raw, &free_head_, sizeof(void *));
    free_head_ = raw;
    live_[index] = false;
    ++free_count_;
    return true;
  }

  // True iff ptr is the start of a slot inside this pool (not necessarily
  // currently allocated).
  [[nodiscard]] bool owns(const T *ptr) const noexcept {
    if (ptr == nullptr)
      return false;
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    const auto base = reinterpret_cast<std::uintptr_t>(pool_);
    if (addr < base)
      return false;
    const auto offset = addr - base;
    return offset < sizeof(pool_) && (offset % kSlotSize) == 0;
  }

  [[nodiscard]] bool is_full() const noexcept { return free_count_ == 0; }
  [[nodiscard]] std::size_t available() const noexcept { return free_count_; }
  [[nodiscard]] std::size_t allocated() const noexcept {
    return Capacity - free_count_;
  }
  [[nodiscard]] static constexpr std::size_t capacity() noexcept {
    return Capacity;
  }

private:
  void *slotPtr(std::size_t index) noexcept {
    return static_cast<void *>(pool_ + kSlotSize * index);
  }

  std::size_t slotIndex(const void *ptr) const noexcept {
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    const auto base = reinterpret_cast<std::uintptr_t>(pool_);
    return static_cast<std::size_t>((addr - base) / kSlotSize);
  }

  alignas(alignof(T)) std::byte pool_[kSlotSize * Capacity];
  bool live_[Capacity]{};
  void *free_head_{nullptr};
  std::size_t free_count_{0};
};
