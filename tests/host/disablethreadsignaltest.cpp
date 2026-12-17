// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of __disable_threadsignal (syscall 331, kernel/signals.h).
//
// A thread that took the call takes no guest signal at all: its blocked mask and its suspend count
// are left alone, and what it held goes onward under each signal's own number -- Linux then picks
// another thread of the process for it. The production paths run here with real threads and real
// signal delivery, each on its own signal so that no scenario disturbs another:
//   1. a mask holding two distinct signals hands both onward, and neither one is dropped;
//   2. a peer sleeping in guest_sigsuspend wakes for a signal handed onward from such a thread;
//   3. a disabled thread's own wait ends after one signal instead of taking its own again;
//   4. a caught SIGCHLD handed onward keeps the child's PID and exit status instead of the
//      self-sent SI_USER a re-send would carry.
// The rest checks what the transition does to a thread itself, and that the reset a handed-out
// block gets cannot leave its next thread unable to receive signals.
//   scripts/test-host.sh (links the kernel's own files, as tests/host/workqtest.cpp does)
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../../kernel/darwin.h"
#include "../../kernel/proc.h"
#include "../../kernel/signals.h"

namespace idroid {
char g_exe_path[1024];  // the test replaces kernel/main.cpp
}

// The kernel's own process-wide handler (kernel/signals.cpp): it queues what it received, and for
// a signal handed onward it keeps the siginfo and sender already standing rather than its own.
extern "C" void idroid_signal_dispatch(int sig, siginfo_t* si, void* ctx);

using idroid::ThreadHost;
using idroid::all_deliverable_darwin_mask;
using idroid::guest_disable_threadsignal;
using idroid::guest_disable_threadsignal_stop;
using idroid::guest_signal_takes;
using idroid::guest_signals_off;
using idroid::guest_sigsuspend;
using idroid::guest_thread_signals_reset;
using idroid::proc::darwin_signal_to_linux;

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

constexpr uint32_t bit(int dsig) { return 1u << (dsig - 1); }

// What each host signal carried when it arrived here, and how often.
std::atomic<int> g_seen[64];
std::atomic<int> g_seen_pid[64];
std::atomic<int> g_seen_status[64];

void handler(int sig, siginfo_t* si, void* ctx) {
  if (sig >= 0 && sig < 64) {
    g_seen[sig].fetch_add(1, std::memory_order_relaxed);
    if (si) {
      g_seen_pid[sig].store(si->si_pid, std::memory_order_relaxed);
      g_seen_status[sig].store(si->si_status, std::memory_order_relaxed);
    }
  }
  idroid_signal_dispatch(sig, si, ctx);
}

bool install_for(int dsig) {
  const int lsig = darwin_signal_to_linux(dsig);
  if (lsig <= 0 || lsig >= 64) return false;
  struct sigaction sa{};
  sa.sa_sigaction = handler;
  sa.sa_flags = SA_SIGINFO;
  sigemptyset(&sa.sa_mask);
  return sigaction(lsig, &sa, nullptr) == 0;
}

// Waits, up to a second, for a signal to arrive here.
bool seen(int lsig, int by) {
  for (int i = 0; i < 100; ++i) {
    if (g_seen[lsig].load(std::memory_order_acquire) >= by) return true;
    usleep(10000);
  }
  return g_seen[lsig].load(std::memory_order_acquire) >= by;
}

// A thread waiting in guest_sigsuspend, started when its scenario asks for it.
struct Wait {
  ThreadHost* th;
  uint32_t dmask = 0;
  bool disabled = false;  // it takes no more signals before waiting
  std::atomic<bool> go{false};
  std::atomic<int> result{-1};
};

void* wait_thread(void* arg) {
  Wait* w = static_cast<Wait*>(arg);
  while (!w->go.load(std::memory_order_acquire)) usleep(2000);
  if (w->disabled) guest_disable_threadsignal(w->th);
  w->result.store(guest_sigsuspend(w->th, w->dmask), std::memory_order_release);
  return nullptr;
}

}  // namespace

int main() {
  // The signals this test moves about, each with its own Darwin number.
  const int d_alrm = 14, d_term = 15, d_chld = 20, d_usr1 = 30, d_usr2 = 31;
  const int l_alrm = darwin_signal_to_linux(d_alrm);
  const int l_term = darwin_signal_to_linux(d_term);
  const int l_chld = darwin_signal_to_linux(d_chld);
  const int l_usr1 = darwin_signal_to_linux(d_usr1);
  const int l_usr2 = darwin_signal_to_linux(d_usr2);
  check(l_alrm > 0 && l_term > 0 && l_chld > 0 && l_usr1 > 0 && l_usr2 > 0,
        "every signal the test moves maps to a host signal");
  check(install_for(d_alrm) && install_for(d_term) && install_for(d_chld) && install_for(d_usr1) &&
            install_for(d_usr2),
        "the kernel's handler stands for the signals the test moves");

  // Every thread is made before this process blocks anything, so each takes the mask it had.
  Wait peer{}, disabled_waiter{}, receiver{};
  ThreadHost peer_th = prepare(), dw_th = prepare(), recv_th = prepare();
  peer_th.guest_sigmask = 0;  // it blocks nothing, so any signal can wake it
  peer.th = &peer_th;
  // The receiver takes only SIGCHLD while it waits, so no other scenario's signal can reach it.
  recv_th.guest_sigmask = all_deliverable_darwin_mask() & ~bit(d_chld);
  receiver.th = &recv_th;
  receiver.dmask = recv_th.guest_sigmask;
  disabled_waiter.th = &dw_th;
  disabled_waiter.disabled = true;
  pthread_t peer_t, dw_t, recv_t;
  pthread_create(&peer_t, nullptr, wait_thread, &peer);
  pthread_create(&dw_t, nullptr, wait_thread, &disabled_waiter);
  pthread_create(&recv_t, nullptr, wait_thread, &receiver);

  // --- what the transition does to a thread ---

  ThreadHost th = prepare();
  check(guest_signal_takes(&th), "a prepared thread takes signals");

  const uint32_t held = bit(d_alrm) | bit(d_term);
  th.pending_sigs = held;
  const uint32_t drained = guest_disable_threadsignal(&th);
  check(drained == held, "the transition hands back every bit the thread held");
  check(guest_signals_off(&th), "the thread no longer takes signals");
  check(th.pending_sigs == 0, "nothing is left pending on a thread that takes no more signals");
  check(th.guest_sigmask == 0x4 && th.suspend_count == 1,
        "its blocked mask and its suspend count are left as they were");
  check(guest_disable_threadsignal(&th) == 0 && guest_signals_off(&th),
        "calling it twice leaves the thread off without handing back anything twice");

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

  ThreadHost peer2 = prepare();
  check(!guest_signal_takes(&th) && guest_signal_takes(&peer2),
        "a disabled thread takes no signal while a peer of it still does");

  guest_disable_threadsignal(nullptr);
  check(!guest_signals_off(nullptr), "a null thread is not off and the call does nothing");

  ThreadHost reused = prepare();
  reused.pending_sigs = bit(13);
  guest_disable_threadsignal(&reused);
  guest_thread_signals_reset(&reused);
  check(guest_signal_takes(&reused), "a block handed out again takes signals");
  check(reused.pending_sigs == 0, "nothing is left pending for the thread that takes the block");
  check(reused.guest_sigmask == 0x4 && reused.suspend_count == 1,
        "the reset leaves the mask and the suspend count it came with alone");
  check(sizeof(ThreadHost) <= ThreadHost::kAltStackOffset,
        "the block still fits below the alternate signal stack");

  // --- 1. two distinct signals both go onward under their own numbers ---

  ThreadHost dying = prepare();
  dying.pending_sigs = bit(d_usr1) | bit(d_usr2);
  guest_disable_threadsignal_stop(&dying);
  check(dying.pending_sigs == 0, "what the thread held is handed onward rather than left on it");
  check(seen(l_usr1, 1) && seen(l_usr2, 1),
        "both signals a disabled thread held reach a thread of the process, and neither is dropped");
  check((__atomic_load_n(&g_pending_guest_sigs, __ATOMIC_ACQUIRE) & (bit(d_usr1) | bit(d_usr2))) ==
            (bit(d_usr1) | bit(d_usr2)),
        "both stand pending for a thread to take");

  // --- 2. a peer waiting in guest_sigsuspend wakes for a signal handed onward ---

  __atomic_store_n(&g_pending_guest_sigs, 0, __ATOMIC_RELEASE);
  peer.go.store(true, std::memory_order_release);
  ThreadHost other = prepare();
  other.pending_sigs = bit(d_alrm);
  guest_disable_threadsignal_stop(&other);
  pthread_join(peer_t, nullptr);
  check(peer.result.load(std::memory_order_acquire) == idroid::darwin::EINTR_,
        "a peer waiting in guest_sigsuspend wakes for a signal handed onward from a disabled thread");

  // --- 3. a disabled thread's own wait ends after one signal instead of taking it again ---

  disabled_waiter.go.store(true, std::memory_order_release);
  ThreadHost sender = prepare();
  sender.pending_sigs = bit(d_term);
  guest_disable_threadsignal_stop(&sender);
  pthread_join(dw_t, nullptr);
  check(disabled_waiter.result.load(std::memory_order_acquire) == idroid::darwin::EINTR_,
        "a disabled thread's wait ends after the signal handed to it");
  check(g_seen[l_term].load(std::memory_order_relaxed) == 1,
        "that disabled thread takes the signal once, not its own signal again");

  // --- 4. a caught SIGCHLD keeps the child's PID and exit status through the handoff ---

  pid_t child = fork();
  int child_pid = -1, child_status = -1;
  if (child == 0) {
    _exit(7);
  } else if (child > 0) {
    int st = 0;
    waitpid(child, &st, 0);
    child_pid = child;
    child_status = WEXITSTATUS(st);
  }
  check(child_pid > 0 && child_status == 7, "the child ran and its exit status is known");
  // What a caught SIGCHLD left standing when the thread holding it stopped taking signals.
  g_pending_siginfo[d_chld] = {};
  g_pending_siginfo[d_chld].si_signo = l_chld;
  g_pending_siginfo[d_chld].si_pid = child_pid;
  g_pending_siginfo[d_chld].si_status = child_status << 8;
  g_pending_sender_pid[d_chld] = child_pid;
  __atomic_store_n(&g_pending_guest_sigs, 0, __ATOMIC_RELEASE);

  ThreadHost last = prepare();
  last.pending_sigs = bit(d_chld);
  guest_disable_threadsignal_stop(&last);
  check(g_forwarded_siginfo[d_chld] == 1,
        "a SIGCHLD handed onward carries that it keeps the information already standing");
  receiver.go.store(true, std::memory_order_release);
  pthread_join(recv_t, nullptr);
  check(g_seen[l_chld].load(std::memory_order_relaxed) > 0,
        "the SIGCHLD reaches a thread that takes signals");
  check(g_pending_siginfo[d_chld].si_pid == child_pid &&
            (g_pending_siginfo[d_chld].si_status >> 8) == child_status &&
            g_pending_sender_pid[d_chld] == child_pid,
        "the receiving thread reads the child's PID and exit status, not its own re-send");
  check(g_forwarded_siginfo[d_chld] == 0,
        "the information is consumed exactly once, not again by the next signal");
  check((__atomic_load_n(&g_pending_guest_sigs, __ATOMIC_ACQUIRE) & bit(d_chld)) != 0,
        "the SIGCHLD stands pending for a thread to take");

  if (failures) return 1;
  printf("all disablethreadsignaltest checks passed\n");
  return 0;
}