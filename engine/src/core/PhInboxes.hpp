#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

// What a source (a webhook, a mailbox, a database channel) hands to whoever
// listens: each listener's own queue, kept until taken. A queue is bounded,
// so one that stops taking does not grow without end. Any thread.
template <typename Item, typename Filter> class PhInboxes {
public:
  class Inbox {
  public:
    explicit Inbox(Filter f) : filter(std::move(f)) {}
    const Filter filter;

    // What arrived since taken last, oldest first.
    std::vector<Item> take() {
      std::lock_guard lock(_mutex);
      std::vector<Item> taken(std::make_move_iterator(_items.begin()),
                              std::make_move_iterator(_items.end()));
      _items.clear();
      return taken;
    }
    size_t size() const {
      std::lock_guard lock(_mutex);
      return _items.size();
    }

  private:
    friend class PhInboxes;
    mutable std::mutex _mutex;
    std::deque<Item> _items;
  };

  std::shared_ptr<Inbox> open(Filter filter) {
    auto inbox = std::make_shared<Inbox>(std::move(filter));
    std::lock_guard lock(_mutex);
    _inboxes.push_back(inbox);
    return inbox;
  }
  void close(const std::shared_ptr<Inbox> &inbox) {
    std::lock_guard lock(_mutex);
    std::erase(_inboxes, inbox);
  }

  // `item` into each inbox `wants(filter, item)` says yes to. Past `limit`
  // an inbox drops its oldest, which go to `dropped` when given. How many
  // took it.
  template <typename Wants>
  size_t deliver(const Item &item, size_t limit, Wants &&wants,
                 std::vector<Item> *dropped = nullptr) {
    std::lock_guard lock(_mutex);
    size_t taken = 0;
    for (const auto &inbox : _inboxes) {
      if (!wants(inbox->filter, item))
        continue;
      std::lock_guard inboxLock(inbox->_mutex);
      inbox->_items.push_back(item);
      while (inbox->_items.size() > std::max<size_t>(limit, 1)) {
        if (dropped)
          dropped->push_back(std::move(inbox->_items.front()));
        inbox->_items.pop_front();
        ++_dropped;
      }
      ++taken;
    }
    return taken;
  }

  // The filters of the inboxes open now (a database listens to their
  // channels).
  std::vector<Filter> filters() const {
    std::lock_guard lock(_mutex);
    std::vector<Filter> out;
    for (const auto &inbox : _inboxes)
      out.push_back(inbox->filter);
    return out;
  }
  bool empty() const {
    std::lock_guard lock(_mutex);
    return _inboxes.empty();
  }
  // How many were dropped, since this was made.
  size_t dropped() const {
    std::lock_guard lock(_mutex);
    return _dropped;
  }

private:
  mutable std::mutex _mutex;
  std::vector<std::shared_ptr<Inbox>> _inboxes;
  size_t _dropped = 0;
};
