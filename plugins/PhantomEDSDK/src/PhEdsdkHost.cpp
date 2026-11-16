#include "PhEdsdkHost.hpp"

#include "PhEdsdkValues.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

#include <EDSDK.h>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#endif

namespace {

// How often the camera's events are asked for when there is nothing to do. What
// a shutter's picture waits at most before its download starts.
constexpr auto kEventInterval = std::chrono::milliseconds(20);

} // namespace

struct PhEdsdkHost::Impl {
  struct Job {
    std::function<void()> fn;
    bool done = false;
  };

  std::mutex mutex;
  std::condition_variable_any wake;
  std::condition_variable finished;
  std::vector<std::shared_ptr<Job>> jobs;
  std::jthread thread;
  std::thread::id threadId;
  bool ready = false;  // the thread said how the SDK started
  bool failed = false; // and it did not
  std::string error;

  void drain() {
    for (;;) {
      std::vector<std::shared_ptr<Job>> batch;
      {
        std::lock_guard<std::mutex> lock(mutex);
        batch.swap(jobs);
      }
      if (batch.empty())
        return;
      for (auto &job : batch) {
        job->fn();
        {
          std::lock_guard<std::mutex> lock(mutex);
          job->done = true;
        }
        finished.notify_all();
      }
    }
  }

  void loop(std::stop_token stop) {
#ifdef _WIN32
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif
    const EdsError err = EdsInitializeSDK();
    {
      std::lock_guard<std::mutex> lock(mutex);
      threadId = std::this_thread::get_id();
      ready = true;
      failed = err != EDS_ERR_OK;
      if (failed)
        error = "Canon's EDSDK would not start: " + phEdsdkErrorText(err);
    }
    finished.notify_all();

    if (!failed) {
      while (!stop.stop_requested()) {
        drain();
        EdsGetEvent();
#ifdef _WIN32
        // The SDK's windows, for what it does not hand to EdsGetEvent.
        MSG message;
        while (PeekMessage(&message, nullptr, 0, 0, PM_REMOVE)) {
          TranslateMessage(&message);
          DispatchMessage(&message);
        }
#endif
        std::unique_lock<std::mutex> lock(mutex);
        wake.wait_for(lock, stop, kEventInterval,
                      [&] { return !jobs.empty(); });
      }
      drain();
      EdsTerminateSDK();
    }
#ifdef _WIN32
    CoUninitialize();
#endif
  }
};

PhEdsdkHost &PhEdsdkHost::instance() {
  static PhEdsdkHost host;
  return host;
}

PhEdsdkHost::PhEdsdkHost() : _impl(new Impl) {}

PhEdsdkHost::~PhEdsdkHost() {
  shutdown();
  delete _impl;
}

bool PhEdsdkHost::run(const std::function<void()> &fn) {
  std::unique_lock<std::mutex> lock(_impl->mutex);
  if (_impl->ready && std::this_thread::get_id() == _impl->threadId) {
    lock.unlock();
    fn();
    return true;
  }
  if (!_impl->thread.joinable())
    _impl->thread = std::jthread(
        [impl = _impl](std::stop_token stop) { impl->loop(stop); });
  _impl->finished.wait(lock, [&] { return _impl->ready; });
  if (_impl->failed)
    return false;
  auto job = std::make_shared<Impl::Job>();
  job->fn = fn;
  _impl->jobs.push_back(job);
  _impl->wake.notify_all();
  _impl->finished.wait(lock, [&] { return job->done; });
  return true;
}

std::string PhEdsdkHost::startError() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->error;
}

void PhEdsdkHost::shutdown() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (!_impl->thread.joinable())
      return;
  }
  _impl->thread.request_stop();
  _impl->wake.notify_all();
  _impl->thread.join();
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->thread = {};
  _impl->ready = false;
  _impl->failed = false;
  _impl->error.clear();
}
