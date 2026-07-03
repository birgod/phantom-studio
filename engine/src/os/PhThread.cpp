#include "PhThread.hpp"

#include <string>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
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

void setCurrentThreadPriority(Priority priority) {
#if defined(_WIN32)
  int winPriority = THREAD_PRIORITY_NORMAL;
  if (priority == Priority::Low)
    winPriority = THREAD_PRIORITY_BELOW_NORMAL;
  else if (priority == Priority::High)
    winPriority = THREAD_PRIORITY_ABOVE_NORMAL;
  SetThreadPriority(GetCurrentThread(), winPriority);
#elif defined(__linux__) || defined(__APPLE__)
  sched_param param{};
  if (priority == Priority::Low)
    param.sched_priority = 1;
  else if (priority == Priority::High)
    param.sched_priority = 2;
  pthread_setschedparam(pthread_self(), SCHED_OTHER, &param);
#else
  (void)priority;
#endif
}

uint32_t hardwareConcurrency() {
  return static_cast<uint32_t>(std::thread::hardware_concurrency());
}

} // namespace PhThread
