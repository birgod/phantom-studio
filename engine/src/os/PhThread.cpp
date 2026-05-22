#include "PhThread.hpp"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

PhThread::PhThread() = default;

PhThread::~PhThread() {
  if (_thread.joinable())
    _thread.join();
}

PhThread::PhThread(PhThread &&other) noexcept
    : _thread(std::move(other._thread)) {}

PhThread &PhThread::operator=(PhThread &&other) noexcept {
  if (this == &other)
    return *this;
  if (_thread.joinable())
    _thread.join();
  _thread = std::move(other._thread);
  return *this;
}

void PhThread::start(std::function<void()> func) {
  if (_thread.joinable())
    _thread.join();
  _thread = std::thread(std::move(func));
}

void PhThread::join() {
  if (_thread.joinable())
    _thread.join();
}

bool PhThread::joinable() const { return _thread.joinable(); }

void PhThread::detach() {
  if (_thread.joinable())
    _thread.detach();
}

void PhThread::setName(const std::string &name) {
  if (!_thread.joinable())
    return;
#if defined(_WIN32)
  auto handle = reinterpret_cast<HANDLE>(_thread.native_handle());
  auto wname = std::wstring(name.begin(), name.end());
  SetThreadDescription(handle, wname.c_str());
#elif defined(__APPLE__)
  // macOS only allows setting the name of the current thread
  (void)name;
#elif defined(__linux__)
  pthread_setname_np(_thread.native_handle(), name.substr(0, 15).c_str());
#endif
}

void PhThread::setPriority(Priority priority) {
  if (!_thread.joinable())
    return;
#if defined(_WIN32)
  auto handle = reinterpret_cast<HANDLE>(_thread.native_handle());
  int winPriority = THREAD_PRIORITY_NORMAL;
  if (priority == Priority::Low)
    winPriority = THREAD_PRIORITY_BELOW_NORMAL;
  else if (priority == Priority::High)
    winPriority = THREAD_PRIORITY_ABOVE_NORMAL;
  SetThreadPriority(handle, winPriority);
#elif defined(__linux__) || defined(__APPLE__)
  sched_param param{};
  int policy = SCHED_OTHER;
  if (priority == Priority::Low)
    param.sched_priority = 1;
  else if (priority == Priority::Normal)
    param.sched_priority = 0;
  else if (priority == Priority::High)
    param.sched_priority = 2;
  pthread_setschedparam(_thread.native_handle(), policy, &param);
#endif
}

uint32_t PhThread::hardwareConcurrency() {
  return static_cast<uint32_t>(std::thread::hardware_concurrency());
}
