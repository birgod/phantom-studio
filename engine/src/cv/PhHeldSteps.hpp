#pragma once

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// The steps a server of ways (optical flow, box tracking) has handed out. A
// step is its provider's code -- a plugin's, unmapped when it goes -- and
// whoever asked for one keeps it as long as it likes, so the server keeps the
// step itself and hands out a stand-in. When the provider is unregistered the
// steps inside are destroyed (a run under way first finishes), and the
// stand-ins answer that the way is gone.
class PhHeldSteps {
public:
  struct Held {
    std::mutex mutex;
    std::string provider;
    std::string method;
    virtual ~Held() = default;
    virtual void drop() = 0;
    std::string gone() const {
      return "'" + method + "' is gone: its plugin was unloaded.";
    }
  };

  template <typename Step> struct HeldOf final : Held {
    std::unique_ptr<Step> step;
    void drop() override { step.reset(); }
  };

  // A step to hand out a stand-in for.
  template <typename Step>
  std::shared_ptr<HeldOf<Step>> hold(std::unique_ptr<Step> step,
                                     std::string provider, std::string method) {
    auto held = std::make_shared<HeldOf<Step>>();
    held->step = std::move(step);
    held->provider = std::move(provider);
    held->method = std::move(method);
    std::lock_guard lock(_mutex);
    std::erase_if(_served, [](const auto &weak) { return weak.expired(); });
    _served.push_back(held);
    return held;
  }

  // Every step of the provider of this name destroyed.
  void drop(const std::string &provider) {
    std::lock_guard lock(_mutex);
    std::erase_if(_served, [](const auto &weak) { return weak.expired(); });
    for (const auto &weak : _served)
      if (auto held = weak.lock(); held && held->provider == provider) {
        std::lock_guard stepLock(held->mutex);
        held->drop();
      }
  }

private:
  std::mutex _mutex;
  std::vector<std::weak_ptr<Held>> _served;
};
