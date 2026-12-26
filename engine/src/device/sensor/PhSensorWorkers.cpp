#include "device/sensor/PhSensorWorkers.hpp"

#include "os/PhThread.hpp"

#include <algorithm>

PhSensorWorkers::PhSensorWorkers()
    : _count(
          std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 1, 4)) {}

PhSensorWorkers::~PhSensorWorkers() {
  {
    std::lock_guard lock(_mutex);
    _isStopping = true;
    _tasks.clear();
  }
  _wake.notify_all();
  for (std::thread &thread : _threads)
    thread.join();
}

void PhSensorWorkers::add(std::function<void()> task) {
  {
    std::lock_guard lock(_mutex);
    _tasks.push_back(std::move(task));
  }
  if (_threads.empty())
    for (size_t i = 0; i < _count; ++i)
      _threads.emplace_back([this] { run(); });
  _wake.notify_one();
}

void PhSensorWorkers::run() {
  PhThread::setCurrentThreadName("SensorCodec");
  for (;;) {
    std::function<void()> task;
    {
      std::unique_lock lock(_mutex);
      _wake.wait(lock, [this] { return _isStopping || !_tasks.empty(); });
      if (_isStopping)
        return;
      task = std::move(_tasks.front());
      _tasks.pop_front();
    }
    task();
  }
}
