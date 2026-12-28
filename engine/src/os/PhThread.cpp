#include "os/PhThread.hpp"

#include <algorithm>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <sched.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace PhThread {

void setCurrentThreadName(std::string_view name) {
#if defined(_WIN32)
  const std::wstring wname(name.begin(), name.end());
  SetThreadDescription(GetCurrentThread(), wname.c_str());
#elif defined(__APPLE__)
  pthread_setname_np(std::string(name).c_str());
#elif defined(__linux__)
  // Linux limits thread names to 15 characters plus null terminator.
  pthread_setname_np(pthread_self(), std::string(name.substr(0, 15)).c_str());
#else
  (void)name;
#endif
}

#if defined(__APPLE__)
namespace {
// Where a priority sits in the range a scheduling policy has. Unlike Linux,
// SCHED_OTHER here has a real range to move within: 15 to 47, with a thread
// starting in the middle, at 31.
int schedulingPriority(int policy, Priority priority) {
  const int lowest = sched_get_priority_min(policy);
  const int highest = sched_get_priority_max(policy);
  const int middle = lowest + (highest - lowest) / 2;
  if (priority == Priority::Low)
    return lowest + (middle - lowest) / 2;
  if (priority == Priority::High)
    return middle + (highest - middle) / 2;
  return middle;
}
} // namespace
#endif

namespace {
thread_local Priority askedPriority = Priority::Normal;
}

Priority currentThreadPriority() { return askedPriority; }

// ⚠️ Priority is a request, and on a desktop Linux it is usually refused.
// Measured on a stock machine: SCHED_OTHER's only valid sched_priority is 0
// (min == max == 0), so pthread_setschedparam with anything else returns EINVAL
// and changes nothing; RLIMIT_NICE is 0, so lowering the nice value is refused
// with EACCES; and RLIMIT_RTPRIO is 0, so SCHED_RR is refused with EPERM.
//
// What that leaves is **raising** the nice value, which always works. So the
// way to make a deadline-bound thread relatively more important here is to make
// the background ones less so -- not to promote the important one. High is
// still asked for, because Windows grants it and an administrator can grant it
// here, but nothing may depend on it.
void setCurrentThreadPriority(Priority priority) {
  askedPriority = priority;
#if defined(_WIN32)
  int winPriority = THREAD_PRIORITY_NORMAL;
  if (priority == Priority::Low)
    winPriority = THREAD_PRIORITY_BELOW_NORMAL;
  else if (priority == Priority::High)
    winPriority = THREAD_PRIORITY_ABOVE_NORMAL;
  SetThreadPriority(GetCurrentThread(), winPriority);
#elif defined(__APPLE__)
  int policy = SCHED_OTHER;
  sched_param param{};
  if (pthread_getschedparam(pthread_self(), &policy, &param) != 0)
    return;
  param.sched_priority = schedulingPriority(policy, priority);
  pthread_setschedparam(pthread_self(), policy, &param);
#elif defined(__linux__)
  // The knob SCHED_OTHER actually has. Per-thread: Linux's setpriority takes a
  // thread id here, not just a process id.
  int niceness = 0;
  if (priority == Priority::Low)
    niceness = 5;
  else if (priority == Priority::High)
    niceness = -5;
  const pid_t tid = static_cast<pid_t>(syscall(SYS_gettid));
  // Nothing to do when it is refused: the thread runs at the priority it has,
  // which is the normal one.
  (void)setpriority(PRIO_PROCESS, tid, niceness);
#else
  (void)priority;
#endif
}

// ⚠️ Two things stand between a sleep ending and the thread going on, on
// macOS, and each was measured to put a scene's step in the wrong place.
//
// The timer. How far macOS lets one slip is set per thread, as its latency
// tier, and a thread starts in the second of them. On an M4 a 14ms sleep -- by
// sleep_until, by a condition variable, by nanosleep, all alike -- ended 3.0ms
// late on average and 3.6ms at worst there, and 1 to 2ms late in the first.
// Everything that paces by sleeping leaves itself about 2ms to cover the rest
// by spinning (PhSceneRuntime), so in the second tier every frame came late,
// and a scene keeping its own rate kept 51 frames a second for 60. Neither a
// quality-of-service class nor asking for the whole process (a task's own
// tiers, an activity that says latency is critical) moves a thread out of its
// tier.
//
// The thread's turn. Woken, a thread of ordinary priority runs when a core is
// free of other ordinary work, and now and then none is for most of a
// scheduler quantum. Six threads sleeping to one 16.6ms beat for five
// minutes: those at 31, where a thread starts, woke 5 to 13ms late two or
// three times each -- all of them at the same beats -- and those at High,
// never. A quality-of-service class does not do it either: what priority one
// comes to depends on whether the application is in front, and a show runs
// with its editor behind or in the tray. A priority set outright is kept.
//
// So the tier is set and the priority raised to High, unless it is higher
// already. Not on the main thread, whose priority is the application's and
// the window system's to manage: there only the timer is asked for. And not
// real-time scheduling, the one thing that brings a timer under a
// millisecond: that is for threads that do little, which a scene's is not.
//
// Nothing to ask elsewhere. Windows' timer resolution is the process's, which
// the engine sets at start, and Linux's slack is 50 microseconds.
void setCurrentThreadPunctual() {
#if defined(__APPLE__)
  thread_latency_qos_policy_data_t tier{LATENCY_QOS_TIER_0};
  thread_policy_set(pthread_mach_thread_np(pthread_self()),
                    THREAD_LATENCY_QOS_POLICY,
                    reinterpret_cast<thread_policy_t>(&tier),
                    THREAD_LATENCY_QOS_POLICY_COUNT);
  if (pthread_main_np())
    return;
  int policy = SCHED_OTHER;
  sched_param param{};
  if (pthread_getschedparam(pthread_self(), &policy, &param) != 0)
    return;
  const int high = schedulingPriority(policy, Priority::High);
  if (param.sched_priority < high) {
    param.sched_priority = high;
    pthread_setschedparam(pthread_self(), policy, &param);
  }
#endif
}

uint32_t hardwareConcurrency() {
  return static_cast<uint32_t>(std::thread::hardware_concurrency());
}

// ⚠️ An inference library left to choose takes the whole machine, and its
// threads spin while they wait for each other. Two at once -- a transcription
// while the last answer is still being voiced -- is then more threads than
// cores, and a preempted thread holds up all the others spinning on it.
// Measured on 16 threads (i7-1260P), three scene-like threads stepping at
// 60fps beside Whisper (8 threads) and VOICEVOX (its own choice): the scenes
// ran at 28 to 53fps, and the transcription itself took 7s instead of 1.5s.
// At 4 threads each the scenes held 60fps and transcribing took about 2s.
// Never fewer than 2 where there are 2: one thread makes a small machine's
// transcription slower than speech.
uint32_t backgroundComputeThreads() {
  const uint32_t threads = hardwareConcurrency();
  return std::max(1u, std::clamp(threads / 4, std::min(threads, 2u), 8u));
}

// ⚠️ Two things Windows does to a process it judges to be in the background,
// either of which undoes a show's timing:
//
// - It stops honouring the process's timer resolution once none of its
//   windows can be seen (Windows 11; 10 from 2004 with the same policy). The
//   1ms the engine asks for (SDL_HINT_TIMER_RESOLUTION) silently becomes the
//   15.6ms default, and every short sleep -- the output worker polls for
//   frames with one -- turns into a sixtieth of a second.
// - It runs the process's threads under EcoQoS ("efficiency mode"): lower
//   clocks, and the efficiency cores where there are any.
//
// Whether it judges so is a heuristic -- a process playing sound was spared
// when measured here, on mains power -- and nothing to rely on: an output with
// no window and no sound, a laptop on battery, a later build of Windows. So
// the process opts out of both, which is what these flags are for. Asking is
// harmless where they are unknown: the call fails and nothing changes.
bool exemptProcessFromBackgroundThrottling() {
#if defined(_WIN32)
  PROCESS_POWER_THROTTLING_STATE state{};
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  // Controlled, and off: never throttle execution speed, always honour the
  // timer resolution asked for.
  state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED |
                      PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  state.StateMask = 0;
  return SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling,
                               &state, sizeof(state)) != FALSE;
#else
  return false;
#endif
}

} // namespace PhThread
