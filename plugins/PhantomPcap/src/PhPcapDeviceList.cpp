#include "PhPcapDeviceList.hpp"

#include "PhPcapApi.hpp"
#include "PhPcapCapture.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// The choices are asked for whether or not a panel is open, and looking wakes
// every adapter's driver, so this is not often.
constexpr auto kGoodFor = std::chrono::seconds(30);

std::mutex gLiveMutex;
std::set<PhPcapDeviceList *> gLive;

} // namespace

struct PhPcapDeviceList::Impl {
  const PhPcapApi *injected = nullptr;

  std::mutex mutex;
  std::vector<PhPcapDevice> devices;
  std::string problem;
  Clock::time_point asked{};
  bool askedYet = false;
  std::jthread lookup;
  std::atomic<bool> lookingUp{false};
  std::atomic<uint64_t> revision{0};

  void lookUp() {
    std::string why;
    std::vector<PhPcapDevice> found;
    if (const PhPcapApi *api = injected ? injected : phPcapLiveApi(why))
      found = phPcapDevices(*api, why);
    bool changed = false;
    {
      std::lock_guard lock(mutex);
      changed = problem != why || found.size() != devices.size() ||
                !std::equal(found.begin(), found.end(), devices.begin(),
                            [](const auto &a, const auto &b) {
                              return a.name == b.name && a.label == b.label;
                            });
      devices = std::move(found);
      problem = why;
    }
    if (changed)
      ++revision;
    lookingUp = false;
  }

  void ask() {
    bool expected = false;
    if (!lookingUp.compare_exchange_strong(expected, true))
      return;
    {
      std::lock_guard lock(mutex);
      asked = Clock::now();
      askedYet = true;
    }
    if (lookup.joinable())
      lookup.join();
    lookup = std::jthread([this] { lookUp(); });
  }

  void finish() {
    if (lookup.joinable())
      lookup.join();
  }
};

PhPcapDeviceList::PhPcapDeviceList() : _impl(std::make_unique<Impl>()) {
  std::lock_guard lock(gLiveMutex);
  gLive.insert(this);
}

PhPcapDeviceList::~PhPcapDeviceList() {
  {
    std::lock_guard lock(gLiveMutex);
    gLive.erase(this);
  }
  _impl->finish();
}

void PhPcapDeviceList::stopAll() {
  std::lock_guard lock(gLiveMutex);
  for (PhPcapDeviceList *list : gLive)
    list->_impl->finish();
}

std::string PhPcapDeviceList::choices(const std::string &current) const {
  Impl &impl = *_impl;
  bool stale;
  std::string lines = "\tChoose an interface";
  bool found = current.empty();
  {
    std::lock_guard lock(impl.mutex);
    stale = !impl.askedYet || Clock::now() - impl.asked >= kGoodFor;
    for (const PhPcapDevice &device : impl.devices) {
      lines += std::format("\n{}\t{}", device.name, device.label);
      found = found || device.name == current;
    }
  }
  if (stale)
    impl.ask();
  // Saved in a project from another computer, or unplugged: still what is set.
  if (!found)
    lines += std::format("\n{}\t{} (not here)", current, current);
  return lines;
}

uint64_t PhPcapDeviceList::revision() const { return _impl->revision; }
void PhPcapDeviceList::refresh() const { _impl->ask(); }
void PhPcapDeviceList::setApi(const PhPcapApi *api) { _impl->injected = api; }
