#include "command/PhCommandServer.hpp"

#include "command/PhCommand.hpp"
#include "command/PhCommandGroup.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <deque>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <stack>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

static constexpr size_t kMaxHistory = 200;

namespace {

thread_local std::shared_ptr<const PhCommandDispatch> tCurrentDispatch;

// A command executed on a thread that owns what it edits, replayed there.
// Its own fields are read under the history lock; the command it carries only
// where the dispatch runs it.
class PhDispatchedCommand final : public PhCommand {
public:
  PhDispatchedCommand(std::unique_ptr<PhCommand> inner,
                      std::shared_ptr<const PhCommandDispatch> dispatch)
      : _inner(std::move(inner)), _dispatch(std::move(dispatch)) {}

  void execute() override {
    (*_dispatch)([this] {
      if (_inner)
        _inner->execute();
    });
  }
  void undo() override {
    (*_dispatch)([this] {
      if (_inner)
        _inner->undo();
    });
  }
  std::string getName() const override {
    return _inner ? _inner->getName() : _name;
  }

  bool canMerge(const PhCommand *other) const override {
    auto *o = dynamic_cast<const PhDispatchedCommand *>(other);
    return o && o->_dispatch == _dispatch && _inner && o->_inner &&
           _inner->canMerge(o->_inner.get());
  }
  void mergeWith(PhCommand *other) override {
    if (auto *o = dynamic_cast<PhDispatchedCommand *>(other);
        o && _inner && o->_inner)
      _inner->mergeWith(o->_inner.get());
  }

  bool runsThrough(const PhCommandDispatch &dispatch) const {
    return _dispatch.get() == &dispatch;
  }
  // Hands over the command it carries, which its thread will never run again,
  // and stays in the history as a step that does nothing.
  std::unique_ptr<PhCommand> release() {
    if (_inner)
      _name = _inner->getName();
    return std::move(_inner);
  }

private:
  std::unique_ptr<PhCommand> _inner;
  std::shared_ptr<const PhCommandDispatch> _dispatch;
  std::string _name;
};

// The commands an entry of the history is made of.
void forEachCommand(PhCommand &entry,
                    const std::function<void(PhCommand &)> &visit) {
  if (auto *group = dynamic_cast<PhCommandGroup *>(&entry))
    group->forEachCommand(visit);
  else
    visit(entry);
}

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

  // The undone commands a new edit replaces, and the oldest past the limit,
  // are handed to the caller to destroy once the lock is let go of: a deleted
  // node goes with its command, which is no work to do holding the history.
  void discardRedo(std::vector<std::shared_ptr<PhCommand>> &released) {
    const auto from = history.begin() + static_cast<std::ptrdiff_t>(cursor);
    std::move(from, history.end(), std::back_inserter(released));
    history.erase(from, history.end());
  }
  void trim(std::vector<std::shared_ptr<PhCommand>> &released) {
    while (history.size() > kMaxHistory) {
      released.push_back(std::move(history.front()));
      history.pop_front();
    }
    cursor = std::min(cursor, history.size());
  }

  std::stack<std::unique_ptr<PhCommandGroup>> groupStack;

  PhSignal<PhHistoryChangedEvent> historyChanged;

  // The history as it is now, to tell once the lock is let go: a listener may
  // ask the server back.
  PhHistoryChangedEvent historyState() const {
    return {static_cast<int>(cursor), static_cast<int>(history.size())};
  }
};

PhCommandServer::PhCommandServer() : _impl(std::make_unique<Impl>()) {}
PhCommandServer::~PhCommandServer() = default;

bool PhCommandServer::initialize() { return true; }

void PhCommandServer::finalize() { clear(); }

void PhCommandServer::execute(std::unique_ptr<PhCommand> cmd) {
  if (!cmd)
    return;
  if (const std::string why = cmd->whyNot(); !why.empty()) {
    PH_LOG_WARN("{}: {}", cmd->getName(), why);
    return;
  }
  if (tCurrentDispatch)
    cmd =
        std::make_unique<PhDispatchedCommand>(std::move(cmd), tCurrentDispatch);

  std::optional<PhHistoryChangedEvent> changed;
  std::vector<std::shared_ptr<PhCommand>> released;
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
        changed = _impl->historyState();
        handled = true;
      }
    }

    if (!handled) {
      _impl->discardRedo(released);

      cmd->execute();

      _impl->history.push_back(std::move(cmd));
      _impl->cursor = _impl->history.size();
      _impl->trim(released);

      changed = _impl->historyState();
    }
  }

  released.clear();
  if (changed)
    _impl->historyChanged.notify(*changed);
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
  std::optional<PhHistoryChangedEvent> changed;
  struct Done {
    Impl &impl;
    std::optional<PhHistoryChangedEvent> &changed;
    ~Done() {
      std::lock_guard lock(impl.mutex);
      impl.replaying = false;
      changed = impl.historyState();
    }
  };
  {
    Done done{*_impl, changed};
    run();
  }
  if (changed)
    _impl->historyChanged.notify(*changed);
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
  std::optional<PhHistoryChangedEvent> changed;
  std::vector<std::shared_ptr<PhCommand>> released;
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
      _impl->discardRedo(released);
      _impl->history.push_back(std::move(group));
      _impl->cursor = _impl->history.size();
      _impl->trim(released);

      changed = _impl->historyState();
    }
  }
  released.clear();
  if (changed)
    _impl->historyChanged.notify(*changed);
}

void PhCommandServer::clear() {
  std::optional<PhHistoryChangedEvent> changed;
  std::deque<std::shared_ptr<PhCommand>> released;
  {
    std::lock_guard lock(_impl->mutex);
    while (!_impl->groupStack.empty())
      _impl->groupStack.pop();
    released.swap(_impl->history);
    _impl->cursor = 0;
    changed = _impl->historyState();
  }
  released.clear();
  if (changed)
    _impl->historyChanged.notify(*changed);
}

void PhCommandServer::forget(const PhCommandDispatch &dispatch) {
  std::vector<std::shared_ptr<PhCommand>> released;
  std::vector<std::unique_ptr<PhCommand>> carried;
  std::optional<PhHistoryChangedEvent> changed;
  {
    std::lock_guard lock(_impl->mutex);
    std::deque<std::shared_ptr<PhCommand>> kept;
    size_t cursor = 0;
    for (size_t i = 0; i < _impl->history.size(); ++i) {
      auto &entry = _impl->history[i];
      size_t total = 0;
      std::vector<PhDispatchedCommand *> bound;
      forEachCommand(*entry, [&](PhCommand &cmd) {
        ++total;
        if (auto *d = dynamic_cast<PhDispatchedCommand *>(&cmd);
            d && d->runsThrough(dispatch))
          bound.push_back(d);
      });
      if (!bound.empty() && bound.size() == total) {
        released.push_back(std::move(entry));
        continue;
      }
      // A step that also edited another scene stays for that part; this
      // scene's part is emptied out, not taken out of the group, which an
      // undo may be walking right now.
      for (auto *d : bound)
        carried.push_back(d->release());
      if (i < _impl->cursor)
        ++cursor;
      // Shared, not moved: when nothing turns out to be this scene's, the
      // history is left as it was -- moved out, it would be left empty
      // entries (and the next look at it would read a null command).
      kept.push_back(entry);
    }
    if (released.empty() && carried.empty())
      return;
    _impl->history = std::move(kept);
    _impl->cursor = cursor;
    changed = _impl->historyState();
  }
  carried.clear();
  released.clear();
  if (changed)
    _impl->historyChanged.notify(*changed);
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

PhSignal<PhHistoryChangedEvent> &PhCommandServer::historyChanged() {
  return _impl->historyChanged;
}

PH_REGISTRATION {
  PhType<PhHistoryChangedEvent>("HistoryChangedEvent")
      .module("Command")
      .constructor<>()
      .property("cursor", &PhHistoryChangedEvent::cursor)
      .meta(PhMeta::Description,
            "How many commands are done; the rest are undone, to redo")
      .property("size", &PhHistoryChangedEvent::size);

  PhType<PhCommandServer>("CommandServer")
      .module("Command")
      .base_class<PhSubsystem>()
      .signal("historyChanged", &PhCommandServer::historyChanged)
      .method("undo", &PhCommandServer::undo)
      .method("redo", &PhCommandServer::redo)
      .method("canUndo", &PhCommandServer::canUndo)
      .method("canRedo", &PhCommandServer::canRedo)
      .method("clear", &PhCommandServer::clear)
      .method("endGroup", &PhCommandServer::endGroup)
      .method("getCursorPosition", &PhCommandServer::getCursorPosition)
      .method("getHistoryNames", &PhCommandServer::getHistoryNames);
}
