// Order matching server entry point.
//
// Two threads:
//   network thread: epoll loop accepts connections, parses wire messages,
//                   pushes Orders into the bounded queue
//   engine thread:  pops Orders and runs them through the matching engine

#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "affinity.hpp"
#include "matching_engine.hpp"
#include "network_layer.hpp"
#include "order.hpp"
#include "order_book.hpp"
#include "order_book_fast.hpp"
#include "ring_buffer.hpp"
#include "spsc_ring_buffer.hpp"

static std::atomic<bool> g_stop{false};

static void sigint_handler(int) {
  g_stop.store(true, std::memory_order_relaxed);
}

struct Options {
  std::uint16_t port = 9000;
  std::string queue = "spsc";
  std::string book = "fast-slab";
  std::string net = "epoll";
  std::string sched = "default";
  int cpu_net = -1;
  int cpu_engine = -1;
  bool exit_on_disconnect = false;
};

template <class Queue, class Book> int runApp(const Options &opt) {
  auto queue = std::make_unique<Queue>();
  auto book = std::make_unique<Book>();

  auto push_fn = [](void *ctx, const Order &o) {
    static_cast<Queue *>(ctx)->push(o);
  };

  std::unique_ptr<INetworkServer> server =
      makeEpollServer(opt.port, push_fn, queue.get(), opt.exit_on_disconnect);
  if (!server) {
    std::fprintf(stderr, "failed to create epoll server\n");
    return 2;
  }
  if (!server->start()) {
    std::fprintf(stderr, "failed to start epoll server on port %u\n",
                 static_cast<unsigned>(opt.port));
    return 2;
  }

  CountingSink counting;
  std::uint64_t processed = 0;

  std::atomic<bool> rt_failed{false};

  std::thread eng_thread([&] {
    if (opt.sched == "pin" || opt.sched == "rt")
      pinThisThread(opt.cpu_engine);
    if (opt.sched == "rt" && !setRealtimeFifo(50)) {
      std::fprintf(stderr,
                   "SCHED_FIFO denied: need CAP_SYS_NICE or realtime rlimit\n");
      rt_failed.store(true, std::memory_order_relaxed);
      g_stop.store(true, std::memory_order_relaxed);
      return;
    }

    MatchingEngine<Book, CountingSink> engine(*book, counting);

    while (true) {
      Order o = queue->pop();
      if (o.id == 0)
        break; // reserved shutdown sentinel
      engine.process(o);
      ++processed;
    }
  });

  std::thread net_thread([&] {
    if (opt.sched != "default" && opt.cpu_net >= 0)
      pinThisThread(opt.cpu_net);
    server->run(g_stop);
    // Wake the engine after the network loop exits.
    if (!rt_failed.load(std::memory_order_relaxed)) {
      Order sentinel{};
      sentinel.id = 0; // reserved shutdown sentinel
      queue->push(sentinel);
    }
  });

  net_thread.join();
  eng_thread.join();

  if (rt_failed.load(std::memory_order_relaxed))
    return 2;

  const NetStats net = server->stats();
  std::printf(
      "\norders=%llu accepted=%llu trades=%llu rejected=%llu invalid=%llu\n"
      "traded_quantity=%llu traded_notional=%llu\n"
      "net: accepts=%llu recv_calls=%llu epoll_waits=%llu bytes=%llu\n"
      "queue: full_waits=%llu empty_waits=%llu\n",
      static_cast<unsigned long long>(processed),
      static_cast<unsigned long long>(counting.accepted),
      static_cast<unsigned long long>(counting.trades),
      static_cast<unsigned long long>(counting.rejected),
      static_cast<unsigned long long>(net.invalid),
      static_cast<unsigned long long>(counting.traded_quantity),
      static_cast<unsigned long long>(counting.traded_notional),
      static_cast<unsigned long long>(net.accepts),
      static_cast<unsigned long long>(net.recv_calls),
      static_cast<unsigned long long>(net.epoll_waits),
      static_cast<unsigned long long>(net.bytes),
      static_cast<unsigned long long>(queue->fullWaits()),
      static_cast<unsigned long long>(queue->emptyWaits()));
  return 0;
}

template <class Queue> int runWithBook(const Options &opt) {
  if (opt.book == "v1")
    return runApp<Queue, OrderBook>(opt);
  if (opt.book == "fast-heap")
    return runApp<Queue, OrderBookFast<(1u << 20), (1u << 16), true>>(opt);
  return runApp<Queue, OrderBookFast<>>(opt);
}

static void usage(const char *argv0) {
  std::printf(
      "usage: %s [options]\n"
      "  --port N                      listen port (default 9000)\n"
      "  --queue mutex|spsc            order queue (default spsc)\n"
      "  --book v1|fast-slab|fast-heap order book (default fast-slab)\n"
      "  --net epoll                   network backend (default epoll)\n"
      "  --sched default|pin|rt        scheduling mode (default default)\n"
      "  --cpu-engine N                engine core for pin/rt\n"
      "  --cpu-net N                   network core when sched != default\n"
      "  --exit-on-disconnect          stop after the last client disconnects\n",
      argv0);
}

int main(int argc, char **argv) {
  std::signal(SIGINT, sigint_handler);

  Options opt;
  for (int i = 1; i < argc; ++i) {
    const char *a = argv[i];
    auto next = [&]() -> const char * {
      return (i + 1 < argc) ? argv[++i] : nullptr;
    };
    if (std::strcmp(a, "--help") == 0) {
      usage(argv[0]);
      return 0;
    } else if (std::strcmp(a, "--port") == 0) {
      if (const char *v = next())
        opt.port = static_cast<std::uint16_t>(std::atoi(v));
    } else if (std::strcmp(a, "--queue") == 0) {
      if (const char *v = next())
        opt.queue = v;
    } else if (std::strcmp(a, "--book") == 0) {
      if (const char *v = next())
        opt.book = v;
    } else if (std::strcmp(a, "--net") == 0) {
      if (const char *v = next())
        opt.net = v;
    } else if (std::strcmp(a, "--exit-on-disconnect") == 0) {
      opt.exit_on_disconnect = true;
    } else if (std::strcmp(a, "--sched") == 0) {
      if (const char *v = next())
        opt.sched = v;
    } else if (std::strcmp(a, "--cpu-engine") == 0) {
      if (const char *v = next())
        opt.cpu_engine = std::atoi(v);
    } else if (std::strcmp(a, "--cpu-net") == 0) {
      if (const char *v = next())
        opt.cpu_net = std::atoi(v);
    } else {
      std::fprintf(stderr, "unknown argument: %s\n", a);
      usage(argv[0]);
      return 1;
    }
  }

  if (opt.queue != "mutex" && opt.queue != "spsc") {
    std::fprintf(stderr, "unsupported --queue: %s\n", opt.queue.c_str());
    return 1;
  }
  if (opt.book != "v1" && opt.book != "fast-slab" && opt.book != "fast-heap") {
    std::fprintf(stderr, "unsupported --book: %s\n", opt.book.c_str());
    return 1;
  }
  if (opt.net != "epoll") {
    std::fprintf(stderr, "unsupported --net: %s\n", opt.net.c_str());
    return 1;
  }

  if (opt.sched != "default" && opt.sched != "pin" && opt.sched != "rt") {
    std::fprintf(stderr, "unsupported --sched: %s\n", opt.sched.c_str());
    return 1;
  }
  if (opt.sched != "default" && opt.cpu_engine < 0) {
    std::fprintf(stderr, "--sched %s requires --cpu-engine\n",
                 opt.sched.c_str());
    return 1;
  }

  if (opt.queue == "spsc") {
    return runWithBook<SpscRingBuffer<16384>>(opt);
  }

  return runWithBook<RingBuffer>(opt);
}
