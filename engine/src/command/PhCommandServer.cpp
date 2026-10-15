#include "PhCommandServer.hpp"
#include "PhCommand.hpp"
#include "PhCommandGroup.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include <deque>
#include <functional>
#include <mutex>
#include <stack>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

static constexpr size_t kMaxHistory = 200;

namespace {

thread_local std::shared_ptr<const PhCommandDispatch> tCurrentDispatch;

// A command executed on a thread that owns what it edits, replayed there.
class PhDispatchedCommand final : public PhCommand {
public:
  PhDispatchedCommand(std::unique_ptr<PhCommand> inner,
                      std::shared_ptr<const PhCommandDispatch> dispatch)
      : _inner(std::move(inner)), _dispatch(std::move(dispatch)) {}

  void execute() override {
    (*_dispatch)([this] { _inner->execute(); });
  }
  void undo() override {
    (*_dispatch)([this] { _inner->undo(); });
  }
  std::string getName() const override { return _inner->getName(); }

  bool canMerge(const PhCommand *other) const override {
    auto *o = dynamic_cast<const PhDispatchedCommand *>(other);
    return o && o->_dispatch == _dispatch && _inner->canMerge(o->_inner.get());
  }
  void mergeWith(PhCommand *other) override {
    if (auto *o = dynamic_cast<PhDispatchedCommand *>(other))
      _inner->mergeWith(o->_inner.get());
  }

private:
  std::unique_ptr<PhCommand> _inner;
  std::shared_ptr<const PhCommandDispatch> _dispatch;
};

} // namespace

PhCommandDispatchScope::PhCommandDispatchScope(
    std::shared_ptr<const PhCommandDispatch> dispatch)
    : _previous(std::exchange(tCurrentDispatch, std::move(dispatch))) {}

PhCommandDispatchScope::~PhCommandDispatchScope() {
  tCurrentDispatch = std::move(_previous);
}

struct PhCommandServer::Impl {
  mutable std::mutex mutex;
  // Shared so an undo or redo running outside the lock keeps its command even
  // when an edit meanwhile discards it from the history.
  std::deque<std::shared_ptr<PhCommand>> history;
  size_t cursor = 0; // points past the last executed command
  // An undo or redo is running its command (outside the lock).
  bool replaying = false;

  std::stack<std::unique_ptr<PhCommandGroup>> groupStack;

  std::unordered_map<size_t, std::function<void()>> historyCallbacks;
  size_t nextCallbackId = 1;

  std::vector<std::function<void()>> historyCallbackSnapshot() const {
    std::vector<std::function<void()>> callbacks;
    callbacks.reserve(historyCallbacks.size());
    for (auto &[id, cb] : historyCallbacks)
      if (cb)
        callbacks.push_back(cb);
    return callbacks;
  }
};

static void
notifyHistoryCallbacks(const std::vector<std::function<void()>> &callbacks) {
  for (const auto &cb : callbacks)
    if (cb)
      cb();
}

PhCommandServer::PhCommandServer() : _impl(std::make_unique<Impl>()) {}
PhCommandServer::~PhCommandServer() = default;

bool PhCommandServer::initialize() { return true; }

void PhCommandServer::finalize() { clear(); }

void PhCommandServer::execute(std::unique_ptr<PhCommand> cmd) {
  if (!cmd)
    return;
  if (tCurrentDispatch)
    cmd = std::make_unique<PhDispatchedCommand>(std::move(cmd),
                                                tCurrentDispatch);

  std::vector<std::function<void()>> callbacks;
  bool handled = false;
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->groupStack.empty()) {
      // Apply eagerly so live state updates; the group replays on redo and
      // reverses on undo as a single step.
      cmd->execute();
      _impl->groupStack.top()->add(std::move(cmd));
      return;
    }

    // Check merge with last command
    if (_impl->cursor > 0) {
      auto *prev = _impl->history[_impl->cursor - 1].get();
      if (prev && prev->canMerge(cmd.get())) {
        prev->mergeWith(cmd.get());
        cmd->execute();
        callbacks = _impl->historyCallbackSnapshot();
        handled = true;
      }
    }

    if (!handled) {
      // Discard redo history
      _impl->history.erase(_impl->history.begin() +
                               static_cast<std::ptrdiff_t>(_impl->cursor),
                           _impl->history.end());

      cmd->execute();

      _impl->history.push_back(std::move(cmd));
      _impl->cursor = _impl->history.size();

      // Trim oldest entries if over limit
      if (_impl->history.size() > kMaxHistory) {
        _impl->history.pop_front();
        _impl->cursor = _impl->history.size();
      }

      callbacks = _impl->historyCallbackSnapshot();
    }
  }

  notifyHistoryCallbacks(callbacks);
}

// The command of an undo or redo runs outside the lock: it may wait for the
// thread that owns what it edits, and that thread may be executing a command
// of its own meanwhile.
void PhCommandServer::undo() {
  std::shared_ptr<PhCommand> cmd;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->cursor == 0 || _impl->replaying)
      return;
    cmd = _impl->history[--_impl->cursor];
    _impl->replaying = true;
  }
  replay([&cmd] { cmd->undo(); });
}

void PhCommandServer::redo() {
  std::shared_ptr<PhCommand> cmd;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->cursor >= _impl->history.size() || _impl->replaying)
      return;
    cmd = _impl->history[_impl->cursor++];
    _impl->replaying = true;
  }
  replay([&cmd] { cmd->execute(); });
}

void PhCommandServer::replay(const std::function<void()> &run) {
  std::vector<std::function<void()>> callbacks;
  struct Done {
    Impl &impl;
    std::vector<std::function<void()>> &callbacks;
    ~Done() {
      std::lock_guard lock(impl.mutex);
      impl.replaying = false;
      callbacks = impl.historyCallbackSnapshot();
    }
  };
  {
    Done done{*_impl, callbacks};
    run();
  }
  notifyHistoryCallbacks(callbacks);
}

bool PhCommandServer::canUndo() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cursor > 0;
}

bool PhCommandServer::canRedo() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cursor < _impl->history.size();
}

void PhCommandServer::beginGroup(std::string_view name) {
  std::lock_guard lock(_impl->mutex);
  _impl->groupStack.push(std::make_unique<PhCommandGroup>(std::string(name)));
}

void PhCommandServer::endGroup() {
  std::vector<std::function<void()>> callbacks;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->groupStack.empty())
      return;

    auto group = std::move(_impl->groupStack.top());
    _impl->groupStack.pop();

    if (group->isEmpty())
      return;

    if (!_impl->groupStack.empty()) {
      _impl->groupStack.top()->add(std::move(group));
    } else {
      // Discard redo history
      _impl->history.erase(_impl->history.begin() +
                               static_cast<std::ptrdiff_t>(_impl->cursor),
                           _impl->history.end());
      _impl->history.push_back(std::move(group));
      _impl->cursor = _impl->history.size();

      if (_impl->history.size() > kMaxHistory) {
        _impl->history.pop_front();
        _impl->cursor = _impl->history.size();
      }

      callbacks = _impl->historyCallbackSnapshot();
    }
  }
  notifyHistoryCallbacks(callbacks);
}

void PhCommandServer::clear() {
  std::vector<std::function<void()>> callbacks;
  {
    std::lock_guard lock(_impl->mutex);
    while (!_impl->groupStack.empty())
      _impl->groupStack.pop();
    _impl->history.clear();
    _impl->cursor = 0;
    callbacks = _impl->historyCallbackSnapshot();
  }
  notifyHistoryCallbacks(callbacks);
}

size_t PhCommandServer::getCursorPosition() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cursor;
}

std::vector<std::string> PhCommandServer::getHistoryNames() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<std::string> names;
  names.reserve(_impl->history.size());
  for (const auto &cmd : _impl->history)
    names.push_back(cmd->getName());
  return names;
}

size_t PhCommandServer::addHistoryChangedCallback(std::function<void()> cb) {
  std::lock_guard lock(_impl->mutex);
  const size_t id = _impl->nextCallbackId++;
  _impl->historyCallbacks.emplace(id, std::move(cb));
  return id;
}

void PhCommandServer::removeHistoryChangedCallback(size_t id) {
  std::lock_guard lock(_impl->mutex);
  _impl->historyCallbacks.erase(id);
}

PH_REGISTRATION {
  PhType<PhCommandServer>("CommandServer")
      .module("Command")
      .base_class<PhSubsystem>()
      .method("undo", &PhCommandServer::undo)
      .method("redo", &PhCommandServer::redo)
      .method("canUndo", &PhCommandServer::canUndo)
      .method("canRedo", &PhCommandServer::canRedo)
      .method("clear", &PhCommandServer::clear)
      .method("endGroup", &PhCommandServer::endGroup)
      .method("getCursorPosition", &PhCommandServer::getCursorPosition)
      .method("getHistoryNames", &PhCommandServer::getHistoryNames);
}
