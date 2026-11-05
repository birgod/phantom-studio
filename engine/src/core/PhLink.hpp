#pragma once

#include <atomic>
#include <cstddef>
#include <memory>

// A link to an object that something else owns, cut by the owner as the
// object goes.
//
// What the link points at is not kept alive by it -- that is the point. The
// object may be held by a unique_ptr, live inside another object, or be torn
// down while links to it are still around; a pointer kept to it would then be
// one to freed memory. A link reads null instead, from the moment its source
// is cut.
//
// Two ends: the owner keeps the PhLinkSource and hands out PhLinks from it.
// Only the source can cut or retarget, so a holder of a link cannot sever it
// for everyone else.
//
// Not a lifetime guarantee across threads: get() reads the pointer atomically,
// but nothing stops the owner from destroying the object right after. Resolve
// and use a link on the thread that owns the object.
//
// Deliberately has no element_type: it is not a reflected reference, and the
// reflection layer treats anything with one as a smart pointer.
template <typename T> class PhLink {
public:
  PhLink() = default;
  PhLink(std::nullptr_t) {}

  // Null once the source is cut, and for a link to nothing.
  T *get() const {
    return _cell ? _cell->load(std::memory_order_acquire) : nullptr;
  }
  explicit operator bool() const { return get() != nullptr; }

private:
  template <typename> friend class PhLinkSource;
  explicit PhLink(std::shared_ptr<std::atomic<T *>> cell)
      : _cell(std::move(cell)) {}

  std::shared_ptr<std::atomic<T *>> _cell;
};

template <typename T> class PhLinkSource {
public:
  PhLinkSource() = default;
  explicit PhLinkSource(T *target)
      : _cell(std::make_shared<std::atomic<T *>>(target)) {}

  // A source that goes away takes its links with it.
  ~PhLinkSource() { cut(); }

  PhLinkSource(const PhLinkSource &) = delete;
  PhLinkSource &operator=(const PhLinkSource &) = delete;
  PhLinkSource(PhLinkSource &&other) noexcept : _cell(std::move(other._cell)) {}
  PhLinkSource &operator=(PhLinkSource &&other) noexcept {
    if (this != &other) {
      cut();
      _cell = std::move(other._cell);
    }
    return *this;
  }

  PhLink<T> link() const { return PhLink<T>(_cell); }

  // The object moved: existing links follow it.
  void retarget(T *target) {
    if (_cell)
      _cell->store(target, std::memory_order_release);
  }

  // Every link reads null from here on. Idempotent.
  void cut() { retarget(nullptr); }

private:
  std::shared_ptr<std::atomic<T *>> _cell;
};
