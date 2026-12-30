#pragma once

#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#endif

// Pin the calling thread to one CPU. Negative cpu leaves affinity unchanged.
inline void pinThisThread(int cpu) {
#ifdef __linux__
  if (cpu < 0)
    return;
  cpu_set_t cpuset;
  CPU_ZERO(&cpuset);
  CPU_SET(static_cast<unsigned>(cpu), &cpuset);
  pthread_setaffinity_np(pthread_self(), sizeof(cpuset), &cpuset);
#else
  (void)cpu;
#endif
}

// Try to switch the calling thread to SCHED_FIFO at prio.
// Returns false if the kernel denies it (e.g. no CAP_SYS_NICE / rt rlimit).
inline bool setRealtimeFifo(int prio) {
#ifdef __linux__
  sched_param sp{};
  sp.sched_priority = prio;
  return pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0;
#else
  (void)prio;
  return false;
#endif
}
