// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of __disable_threadsignal (syscall 331, kernel/signals.h): the thread stops taking
// any signal, and nothing else about it changes -- its blocked mask and its suspend count are
// left alone. What was pending for it does not strand on it: it stands for the process, so a peer
// of it has the signal pending and takes it, and the reset the kernel runs when it hands a block
// out is exercised on a block a thread had turned off, so a block used before cannot leave its
// next thread unable to receive signals.
//   scripts/test-host.sh
#include <cstdio>

#include "../../kernel/signals.h"

// The process-wide bits the helpers below write to. This test links on its own, so it provides
// the one kernel/signals.cpp defines.
uint32_t g_pending_guest_sigs = 0;

namespace {

using idroid::ThreadHost;
using idroid::guest_disable_threadsignal;
using idroid::guest_signal_peer_takes;
using idroid::guest_signal_takes;
using idroid::guest_signals_off;
using idroid::guest_thread_signals_reset;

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
  check(drained == held, "the transition hands back the bits it held, for a peer to be woken with");
  check(guest_signals_off(&th), "the thread no longer takes signals");
  check(th.pending_sigs == 0, "nothing is left pending on a thread that takes no more signals");
  check(g_pending_guest_sigs == held, "what was pending for it stands for the process, not stranded on it");
  check(th.guest_sigmask == 0x4 && th.suspend_count == 1,
        "its blocked mask and its suspend count are left as they were");

  // Calling it again changes nothing: still off, and the process's bits are not doubled.
  guest_disable_threadsignal(&th);
  check(guest_signals_off(&th) && g_pending_guest_sigs == held,
        "calling it twice leaves the thread off without doubling what stands for the process");

  // The signal is a peer's to take, not the disabled thread's: a peer with it unblocked has it
  // pending for it, which is how one waiting in sigsuspend wakes and runs the handler.
  ThreadHost peer = prepare();
  check(!guest_signal_takes(&th) && guest_signal_takes(&peer),
        "a disabled thread takes no signal while a peer of it still does");
  check(((peer.pending_sigs | g_pending_guest_sigs) & ~peer.guest_sigmask) != 0,
        "a peer of the disabled thread has the signal the process stands with pending for it");

  // Which peers a hand-off wakes: one that takes signals and whose mask lets the signal in.
  // A peer that turned signals off, one that blocks every bit the process stands with, the caller
  // itself and no thread at all are not woken.
  ThreadHost blocking = prepare();
  blocking.guest_sigmask = held;  // blocks both bits the process stands with
  ThreadHost turned_off = prepare();
  guest_disable_threadsignal(&turned_off);
  check(guest_signal_peer_takes(&peer, held) && !guest_signal_peer_takes(&blocking, held) &&
        !guest_signal_peer_takes(&turned_off, held) && !guest_signal_peer_takes(&th, held) &&
        !guest_signal_peer_takes(nullptr, held),
        "a hand-off wakes a peer that can take the signal, and no other");

  // A peer that blocks one of the bits but not the other takes the other: the process's signal goes
  // to a thread that lets it in, so blocking part of its mask does not exclude it.
  ThreadHost partial = prepare();
  partial.guest_sigmask = 1u << 14;  // blocks SIGALRM, which the process stands with
  check(guest_signal_peer_takes(&partial, held),
        "a peer that blocks one of the bits still takes the other");

  // A thread waiting in sigsuspend stands with a mask that lets some signals in, and XNU lets it
  // take one of them even where its own mask blocks it; a wait that blocks every bit is not woken.
  ThreadHost waiting = prepare();
  waiting.guest_sigmask = held;
  waiting.sigsuspend_waiting = 1;
  waiting.sigsuspend_wait_mask = held & ~(1u << 15);
  check(guest_signal_peer_takes(&waiting, held),
        "a thread waiting in sigsuspend takes a bit its wait mask lets in");
  ThreadHost fully = prepare();
  fully.guest_sigmask = held;
  fully.sigsuspend_waiting = 1;
  fully.sigsuspend_wait_mask = held;
  check(!guest_signal_peer_takes(&fully, held),
        "a wait that blocks every bit the process stands with is not woken");

  // A signal that lands after the call stands for the process too, so a peer takes it.
  g_pending_guest_sigs = 0;
  ThreadHost other = prepare();
  guest_disable_threadsignal(&other);
  __atomic_fetch_or(&g_pending_guest_sigs, 1u << 1 /*SIGINT*/, __ATOMIC_RELEASE);
  check(other.pending_sigs == 0 && ((other.pending_sigs | g_pending_guest_sigs) & ~other.guest_sigmask) != 0,
        "a signal landing after the call stands for the process and a peer can take it");

  // A null thread is no thread: the call is a no-op and nothing reads as off.
  guest_disable_threadsignal(nullptr);
  check(!guest_signals_off(nullptr), "a null thread is not off and the call does nothing");

  // The reset a handed-out block gets: a block a thread turned off starts its next thread taking
  // signals, with nothing pending for it and the mask and suspend count it came with untouched.
  ThreadHost reused = prepare();
  g_pending_guest_sigs = 0;
  reused.pending_sigs = 1u << 13;
  guest_disable_threadsignal(&reused);
  guest_thread_signals_reset(&reused);
  check(guest_signal_takes(&reused), "a block handed out again takes signals");
  check(reused.pending_sigs == 0, "nothing is left pending for the thread that takes the block");
  check(reused.guest_sigmask == 0x4 && reused.suspend_count == 1,
        "the reset leaves the mask and the suspend count it came with alone");

  // The reset clears the sigsuspend wait state too, so a block used before by a thread standing in
  // a wait cannot make its next thread look like a waiter.
  ThreadHost was_waiting = prepare();
  was_waiting.sigsuspend_waiting = 1;
  was_waiting.sigsuspend_wait_mask = 1u << 3;
  guest_thread_signals_reset(&was_waiting);
  check(!was_waiting.sigsuspend_waiting && was_waiting.sigsuspend_wait_mask == 0,
        "the reset clears the sigsuspend wait state");

  // The block still fits the room a thread's alternate stack has.
  check(sizeof(ThreadHost) <= ThreadHost::kAltStackOffset,
        "the block still fits below the alternate signal stack");

  if (failures) return 1;
  printf("all disablethreadsignaltest checks passed\n");
  return 0;
}
