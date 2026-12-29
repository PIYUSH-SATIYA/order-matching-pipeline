#include "slab_allocator.hpp"

#include "order.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <new>
#include <random>
#include <set>

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "fail: " << message << '\n';
        ++failures;
    }
}

Order makeOrder(OrderId id, Side side = Side::Buy, Price price = 100,
                Quantity qty = 10) {
    Order o{};
    o.id = id;
    o.side = side;
    o.price = price;
    o.quantity = qty;
    return o;
}

using SmallSlab = SlabAllocator<Order, 8>;

struct alignas(64) OverAligned {
    std::uint64_t value;
};

struct LifetimeTracked {
    static int constructions;
    static int destructions;

    std::uint64_t value;
    explicit LifetimeTracked(std::uint64_t v) : value(v) { ++constructions; }
    ~LifetimeTracked() { ++destructions; }
};

int LifetimeTracked::constructions = 0;
int LifetimeTracked::destructions = 0;

void test_basic_allocate_and_counters() {
    SmallSlab slab;
    check(slab.capacity() == 8, "capacity should be 8");
    check(slab.available() == 8, "new pool should be fully available");
    check(slab.allocated() == 0, "new pool should have no allocations");
    check(!slab.is_full(), "new pool should not be full");

    Order* p = slab.allocate();
    check(p != nullptr, "allocate should succeed");
    if (!p) return;
    check(slab.owns(p), "allocate should return an owned slot");
    new (p) Order(makeOrder(1));
    check(p->id == 1, "slot should be usable after placement new");
    check(slab.available() == 7, "available should drop after allocate");
    check(slab.allocated() == 1, "allocated should rise after allocate");

    p->~Order();
    check(slab.deallocate(p), "valid deallocate should succeed");
    check(slab.available() == 8, "available should be restored");
    check(slab.allocated() == 0, "allocated should be cleared");
}

void test_exhaustion_and_recovery() {
    SmallSlab slab;
    std::array<Order*, 8> ptrs{};
    for (std::size_t i = 0; i < 8; ++i) {
        ptrs[i] = slab.allocate();
        check(ptrs[i] != nullptr, "allocate should succeed while filling pool");
        if (!ptrs[i]) return;
        new (ptrs[i]) Order(makeOrder(static_cast<OrderId>(i + 1)));
    }
    check(slab.is_full(), "pool should be full after 8 allocations");
    check(slab.allocate() == nullptr, "allocate should return nullptr when full");

    ptrs[3]->~Order();
    check(slab.deallocate(ptrs[3]), "deallocate one slot should succeed");
    ptrs[3] = nullptr;

    Order* reused = slab.allocate();
    check(reused != nullptr, "allocate should recover after a free");
    if (reused) {
        new (reused) Order(makeOrder(99));
        check(reused->id == 99, "recovered slot should be writable");
        reused->~Order();
        check(slab.deallocate(reused), "recovered slot should deallocate");
    }

    for (auto* p : ptrs) {
        if (!p) continue;
        p->~Order();
        check(slab.deallocate(p), "cleanup deallocate should succeed");
    }
    check(slab.available() == 8, "all slots should be restored");
}

void test_distinct_slots_and_lifo_reuse() {
    SmallSlab slab;
    std::set<Order*> seen;
    std::array<Order*, 8> ptrs{};
    for (auto& p : ptrs) {
        p = slab.allocate();
        check(p != nullptr, "allocate should succeed");
        if (!p) return;
        check(seen.insert(p).second, "allocate should return distinct pointers");
        check(slab.owns(p), "allocated pointer should be owned");
        new (p) Order(makeOrder(1));
    }

    Order* a = ptrs[0];
    Order* b = ptrs[1];
    b->~Order();
    check(slab.deallocate(b), "deallocate b should succeed");
    Order* c = slab.allocate();
    check(c == b, "last freed slot should be reused first");

    if (c) {
        new (c) Order(makeOrder(2));
        for (auto* p : ptrs) {
            if (p == b) continue;
            p->~Order();
            check(slab.deallocate(p), "cleanup deallocate should succeed");
        }
        c->~Order();
        check(slab.deallocate(c), "deallocate reused slot should succeed");
    } else {
        (void)a;
    }
    check(slab.available() == 8, "pool should be fully available after cleanup");
}

void test_shuffled_free_cycles() {
    SmallSlab slab;
    std::mt19937 rng(1337);
    for (int cycle = 0; cycle < 10; ++cycle) {
        std::array<Order*, 8> ptrs{};
        for (auto& p : ptrs) {
            p = slab.allocate();
            check(p != nullptr, "allocate should succeed in every cycle");
            if (!p) return;
            new (p) Order(makeOrder(static_cast<OrderId>(cycle)));
        }
        std::shuffle(ptrs.begin(), ptrs.end(), rng);
        for (auto* p : ptrs) {
            p->~Order();
            check(slab.deallocate(p), "shuffled deallocate should succeed");
        }
        check(slab.available() == 8, "no slot should leak across cycles");
    }
}

void test_owns_and_invalid_deallocate() {
    SmallSlab slab;
    Order stack_order = makeOrder(1);
    Order* heap_order = new Order(makeOrder(2));
    check(!slab.owns(nullptr), "owns should reject nullptr");
    check(!slab.owns(&stack_order), "owns should reject stack pointer");
    check(!slab.owns(heap_order), "owns should reject heap pointer");
    delete heap_order;

    Order* p = slab.allocate();
    check(p != nullptr, "allocate should succeed");
    if (!p) return;
    new (p) Order(makeOrder(3));
    auto* mid = reinterpret_cast<Order*>(reinterpret_cast<char*>(p) + 1);
    check(!slab.owns(mid), "owns should reject mid-slot pointer");
    check(!slab.deallocate(nullptr), "deallocate should reject nullptr");
    check(!slab.deallocate(&stack_order),
          "deallocate should reject foreign pointer");
    check(!slab.deallocate(mid), "deallocate should reject mid-slot pointer");
    check(slab.allocated() == 1,
          "rejected deallocates should leave live slot intact");

    check(slab.deallocate(p), "valid deallocate should succeed");
    check(!slab.deallocate(p), "double free should be rejected");
    check(slab.available() == 8 && slab.allocated() == 0,
          "double free should not change counters");

    std::array<Order*, 8> ptrs{};
    for (auto& q : ptrs) {
        q = slab.allocate();
        check(q != nullptr, "allocate after rejected double free should work");
        if (!q) return;
        check(slab.owns(q), "slot should be owned after double free rejection");
        new (q) Order(makeOrder(4));
    }
    check(slab.is_full(), "pool should fill after rejected double free");
    check(slab.allocate() == nullptr,
          "pool should still exhaust after rejected double free");
    for (auto* q : ptrs) {
        q->~Order();
        check(slab.deallocate(q), "cleanup deallocate should succeed");
    }
}

void test_data_in_other_slots_survives_reuse() {
    SmallSlab slab;
    Order* a = slab.allocate();
    Order* b = slab.allocate();
    Order* c = slab.allocate();
    check(a != nullptr && b != nullptr && c != nullptr,
          "three allocations should succeed");
    if (!a || !b || !c) return;

    new (a) Order(makeOrder(10, Side::Buy, 500, 20));
    new (b) Order(makeOrder(11, Side::Sell, 510, 30));
    new (c) Order(makeOrder(12, Side::Buy, 495, 15));

    b->~Order();
    check(slab.deallocate(b), "deallocate middle slot should succeed");
    Order* d = slab.allocate();
    check(d != nullptr, "reused allocation should succeed");
    if (d) new (d) Order(makeOrder(99, Side::Sell, 600, 5));

    check(a->id == 10 && a->price == 500 && a->quantity == 20,
          "first slot data should be untouched");
    check(c->id == 12 && c->price == 495 && c->quantity == 15,
          "third slot data should be untouched");
    if (d) check(d->id == 99, "reused slot should contain new data");

    a->~Order();
    check(slab.deallocate(a), "deallocate a should succeed");
    c->~Order();
    check(slab.deallocate(c), "deallocate c should succeed");
    if (d) {
        d->~Order();
        check(slab.deallocate(d), "deallocate d should succeed");
    }
    check(slab.available() == 8, "pool should be fully available");
}

void test_over_aligned_type() {
    SlabAllocator<OverAligned, 4> slab;
    std::array<OverAligned*, 4> slots{};
    for (auto& slot : slots) {
        slot = slab.allocate();
        check(slot != nullptr, "over-aligned allocate should succeed");
        if (!slot) return;
        check(reinterpret_cast<std::uintptr_t>(slot) % alignof(OverAligned) == 0,
              "slot should satisfy over-alignment");
        new (slot) OverAligned{42};
        check(slot->value == 42, "over-aligned slot should be writable");
    }
    for (auto* slot : slots) {
        slot->~OverAligned();
        check(slab.deallocate(slot), "over-aligned deallocate should succeed");
    }
}

void test_caller_controls_lifetime() {
    LifetimeTracked::constructions = 0;
    LifetimeTracked::destructions = 0;

    SlabAllocator<LifetimeTracked, 2> slab;
    LifetimeTracked* p = slab.allocate();
    check(p != nullptr, "allocate should return raw storage");
    if (!p) return;
    check(LifetimeTracked::constructions == 0,
          "allocate should not construct the object");

    new (p) LifetimeTracked(123);
    check(LifetimeTracked::constructions == 1, "placement new should construct");
    check(p->value == 123, "constructed value should be readable");

    p->~LifetimeTracked();
    check(LifetimeTracked::destructions == 1,
          "explicit destructor should run once");
    check(slab.deallocate(p), "deallocate should succeed after destruction");
}

void test_capacity_one_and_large() {
    SlabAllocator<Order, 1> one;
    check(one.capacity() == 1 && one.available() == 1,
          "capacity-one pool should start available");
    Order* p = one.allocate();
    check(p != nullptr, "capacity-one allocate should succeed");
    if (p) {
        new (p) Order(makeOrder(1));
        check(one.is_full(), "capacity-one pool should be full");
        check(one.allocate() == nullptr, "capacity-one rejects second allocate");
        p->~Order();
        check(one.deallocate(p), "capacity-one deallocate should succeed");
        check(one.available() == 1, "capacity-one slot should be restored");
    }

    constexpr std::size_t N = 1024;
    SlabAllocator<Order, N> big;
    std::array<Order*, N> ptrs{};
    for (std::size_t i = 0; i < N; ++i) {
        ptrs[i] = big.allocate();
        check(ptrs[i] != nullptr, "large pool allocate should succeed");
        if (!ptrs[i]) return;
        new (ptrs[i]) Order(makeOrder(static_cast<OrderId>(i + 1)));
    }
    check(big.is_full(), "large pool should become full");
    check(big.allocate() == nullptr, "large pool should reject overflow");
    for (auto* q : ptrs) {
        q->~Order();
        check(big.deallocate(q), "large pool deallocate should succeed");
    }
    check(big.available() == N && big.allocated() == 0,
          "large pool should not leak slots");
}

}  // namespace

int main() {
    test_basic_allocate_and_counters();
    test_exhaustion_and_recovery();
    test_distinct_slots_and_lifo_reuse();
    test_shuffled_free_cycles();
    test_owns_and_invalid_deallocate();
    test_data_in_other_slots_survives_reuse();
    test_over_aligned_type();
    test_caller_controls_lifetime();
    test_capacity_one_and_large();

    if (failures != 0) {
        std::cerr << failures << " test check(s) failed.\n";
        return 1;
    }
    std::cout << "All slab allocator tests passed.\n";
    return 0;
}
