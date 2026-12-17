// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of __disable_threadsignal (syscall 331, kernel/signals.h): the thread stops taking
// any signal, the signals already pending for it are dropped, and nothing else about the thread
// -- its blocked mask, its suspend count, another thread's block -- is touched. A block the
// kernel hands out again starts with the flag clear, since thread_prepare clears it by name (it
// sits past fast_q, outside the region that memset covers), and a null thread is no thread.
//   scripts/test-host.sh
#include <cstdio>

#include "../../kernel/signals.h"

namespace {

using idroid::ThreadHost;
using idroid::guest_disable_threadsignal;
using idroid::guest_signals_off;

int failures = 0;

void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

// A block as thread_prepare leaves it: zeroed below fast_q, with the fields it sets.
ThreadHost prepare() {
  ThreadHost th{};
  th.magic = ThreadHost::kMagic;
  th.guest_sigmask = 0x4;  // whatever the thread had blocked
  th.suspend_count = 1;
  return th;
}

}  // namespace

int main() {
  ThreadHost th = prepare();

  // A prepared thread takes signals: the flag starts clear.
  check(!guest_signals_off(&th), "a prepared thread takes signals");
  check(__builtin_offsetof(ThreadHost, signals_off) >= __builtin_offsetof(ThreadHost, fast_q),
        "the flag sits past fast_q, where thread_prepare clears it by name when it hands a block out");

  // Calling it stops delivery to this thread and drops what was pending for it.
  th.pending_sigs = (1u << 14) | (1u << 15);  // SIGALRM and SIGTERM, say
  guest_disable_threadsignal(&th);
  check(guest_signals_off(&th), "the thread no longer takes signals");
  check(th.pending_sigs == 0, "the signals pending for it are dropped");
  check(th.guest_sigmask == 0x4 && th.suspend_count == 1,
        "its blocked mask and its suspend count are left as they were");

  // Calling it again changes nothing: still off, and nothing comes back.
  th.pending_sigs = 1u << 13;
  guest_disable_threadsignal(&th);
  check(guest_signals_off(&th) && th.pending_sigs == 0,
        "calling it twice leaves the thread off with nothing pending");

  // Another thread is its own: turning one off leaves the other taking signals.
  ThreadHost other = prepare();
  guest_disable_threadsignal(&th);
  check(!guest_signals_off(&other), "another thread still takes signals");

  // A null thread is no thread: the call is a no-op and nothing reads as off.
  guest_disable_threadsignal(nullptr);
  check(!guest_signals_off(nullptr), "a null thread is not off and the call does nothing");

  // The block still fits the room a thread's alternate stack has.
  check(sizeof(ThreadHost) <= ThreadHost::kAltStackOffset,
        "the block still fits below the alternate signal stack");

  if (failures) return 1;
  printf("all disablethreadsignaltest checks passed\n");
  return 0;
}