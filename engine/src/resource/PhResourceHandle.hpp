#pragma once

#include <memory>

/**
 * @brief Safe weak reference to a managed resource
 *
 * PhResourceHandle wraps std::weak_ptr so scene nodes can reference resources
 * without preventing their unload. Use lock() before accessing.
 *
 * Example:
 *   PhResourceHandle<PhPbrMaterial3d> mat = material;
 *   if (auto m = mat.lock()) { m->setAlbedo(...); }
 */
template <typename T>
class PhResourceHandle {
  std::weak_ptr<T> _weak;

public:
  PhResourceHandle() = default;
  explicit PhResourceHandle(std::shared_ptr<T> ptr) : _weak(ptr) {}
  PhResourceHandle &operator=(std::shared_ptr<T> ptr) {
    _weak = ptr;
    return *this;
  }

  std::shared_ptr<T> lock() const { return _weak.lock(); }
  bool isValid() const { return !_weak.expired(); }
  void reset() { _weak.reset(); }
};
