// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of __disable_threadsignal (syscall 331, kernel/signals.h): the thread stops taking
// any signal, and nothing else about it changes -- its blocked mask and its suspend count are
// left alone. What was pending for it is handed back so it can go onward under its own signal
// number, and the reset the kernel runs when it hands a block out is exercised on a block a
// thread had turned off, so a block used before cannot leave its next thread unable to receive
// signals.
//   scripts/test-host.sh
#include <cstdio>

#include "../../kernel/signals.h"

// The process-wide bits the kernel keeps. This test links on its own, so it provides the one
// kernel/signals.cpp defines.
uint32_t g_pending_guest_sigs = 0;

using idroid::ThreadHost;
using idroid::all_deliverable_darwin_mask;
using idroid::guest_disable_threadsignal;
using idroid::guest_signal_takes;
using idroid::guest_signals_off;
using idroid::guest_thread_signals_reset;

namespace {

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

  // A prepared thread takes signals.
  check(guest_signal_takes(&th), "a prepared thread takes signals");

  // Calling it stops delivery to this thread and leaves the rest of the thread as it was.
  const uint32_t held = (1u << 14) | (1u << 15);  // SIGALRM and SIGTERM, say
  th.pending_sigs = held;
  const uint32_t drained = guest_disable_threadsignal(&th);
  check(drained == held, "the transition hands back every bit the thread held");
  check(guest_signals_off(&th), "the thread no longer takes signals");
  check(th.pending_sigs == 0, "nothing is left pending on a thread that takes no more signals");
  check(th.guest_sigmask == 0x4 && th.suspend_count == 1,
        "its blocked mask and its suspend count are left as they were");

  // Calling it again changes nothing: still off, and nothing is handed back twice.
  check(guest_disable_threadsignal(&th) == 0 && guest_signals_off(&th),
        "calling it twice leaves the thread off without handing back anything twice");

  // What the thread blocks on the host is every signal a guest can catch, whatever its own mask
  // asks for, so Linux cannot choose this thread for a signal aimed at the process.
  const uint32_t all = all_deliverable_darwin_mask();
  bool every_deliverable = true;
  uint32_t expected = 0;
  for (int dsig : idroid::kDeliverableDarwinSigs) {
    if (!(all & (1u << (dsig - 1)))) every_deliverable = false;
    expected |= 1u << (dsig - 1);
  }
  check(every_deliverable, "the mask covers every signal a guest can catch");
  check(all == expected, "the mask holds exactly one bit per signal a guest can catch");
  check(all != 0, "the mask is not empty");

  // A disabled thread takes no signal while a peer of it still does.
  ThreadHost peer = prepare();
  check(!guest_signal_takes(&th) && guest_signal_takes(&peer),
        "a disabled thread takes no signal while a peer of it still does");

  // A null thread is no thread: the call is a no-op and nothing reads as off.
  guest_disable_threadsignal(nullptr);
  check(!guest_signals_off(nullptr), "a null thread is not off and the call does nothing");

  // The reset a handed-out block gets: a block a thread turned off starts its next thread taking
  // signals, with nothing pending for it and the mask and suspend count it came with untouched.
  ThreadHost reused = prepare();
  reused.pending_sigs = 1u << 13;
  guest_disable_threadsignal(&reused);
  guest_thread_signals_reset(&reused);
  check(guest_signal_takes(&reused), "a block handed out again takes signals");
  check(reused.pending_sigs == 0, "nothing is left pending for the thread that takes the block");
  check(reused.guest_sigmask == 0x4 && reused.suspend_count == 1,
        "the reset leaves the mask and the suspend count it came with alone");

  // The block still fits the room a thread's alternate stack has.
  check(sizeof(ThreadHost) <= ThreadHost::kAltStackOffset,
        "the block still fits below the alternate signal stack");

  if (failures) return 1;
  printf("all disablethreadsignaltest checks passed\n");
  return 0;
}
