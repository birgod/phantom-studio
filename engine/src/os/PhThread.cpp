#include "PhThread.hpp"

#include <string>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <pthread.h>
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
#if defined(_WIN32)
  int winPriority = THREAD_PRIORITY_NORMAL;
  if (priority == Priority::Low)
    winPriority = THREAD_PRIORITY_BELOW_NORMAL;
  else if (priority == Priority::High)
    winPriority = THREAD_PRIORITY_ABOVE_NORMAL;
  SetThreadPriority(GetCurrentThread(), winPriority);
#elif defined(__APPLE__)
  // Unlike Linux, SCHED_OTHER here has a real range to move within.
  int policy = SCHED_OTHER;
  sched_param param{};
  if (pthread_getschedparam(pthread_self(), &policy, &param) != 0)
    return;
  const int lowest = sched_get_priority_min(policy);
  const int highest = sched_get_priority_max(policy);
  const int middle = lowest + (highest - lowest) / 2;
  if (priority == Priority::Low)
    param.sched_priority = lowest + (middle - lowest) / 2;
  else if (priority == Priority::High)
    param.sched_priority = middle + (highest - middle) / 2;
  else
    param.sched_priority = middle;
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

// ⚠️ How far macOS lets a timer slip is set per thread, as its latency tier,
// and a thread starts in the second of them. Measured on an M4, a 14ms sleep
// -- by sleep_until, by a condition variable, by nanosleep, all alike -- ended
// 3.0ms late on average and 3.6ms at worst there, and 1.0ms and 1.1ms in the
// first. Everything that paces by sleeping leaves itself 1.5 to 2ms to cover
// the rest by spinning (PhSceneRuntime), so in the second tier every frame
// came late, and a scene keeping its own rate kept 51 frames a second for 60.
//
// Neither the thread's quality of service nor asking for the whole process
// (a task's own tiers, or an activity that says latency is critical) moves a
// thread out of its tier; only real-time scheduling goes below a millisecond,
// and that is for threads that do little, which a scene's is not.
//
// Nothing to ask elsewhere. Windows' timer resolution is the process's, which
// the engine sets at start, and Linux's slack is 50 microseconds.
void setCurrentThreadTimersPrecise() {
#if defined(__APPLE__)
  thread_latency_qos_policy_data_t policy{LATENCY_QOS_TIER_0};
  thread_policy_set(pthread_mach_thread_np(pthread_self()),
                    THREAD_LATENCY_QOS_POLICY,
                    reinterpret_cast<thread_policy_t>(&policy),
                    THREAD_LATENCY_QOS_POLICY_COUNT);
#endif
}

uint32_t hardwareConcurrency() {
  return static_cast<uint32_t>(std::thread::hardware_concurrency());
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
