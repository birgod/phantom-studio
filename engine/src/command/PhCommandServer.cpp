#include "PhCommandServer.hpp"
#include "PhCommand.hpp"
#include "PhCommandGroup.hpp"
#include "PhLogger.hpp"
#include <deque>
#include <functional>
#include <stack>
#include <string>
#include <unordered_map>

static constexpr size_t kMaxHistory = 200;

struct PhCommandServer::Impl {
  std::deque<std::unique_ptr<PhCommand>> history;
  size_t cursor = 0; // points past the last executed command

  std::stack<std::unique_ptr<PhCommandGroup>> groupStack;

  std::unordered_map<size_t, std::function<void()>> historyCallbacks;
  size_t nextCallbackId = 1;

  void notifyHistoryChanged() {
    for (auto &[id, cb] : historyCallbacks)
      if (cb)
        cb();
  }
};

PhCommandServer::PhCommandServer() : _impl(std::make_unique<Impl>()) {}
PhCommandServer::~PhCommandServer() = default;

bool PhCommandServer::initialize() { return true; }

void PhCommandServer::finalize() { clear(); }

void PhCommandServer::execute(std::unique_ptr<PhCommand> cmd) {
  if (!cmd)
    return;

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
      _impl->notifyHistoryChanged();
      return;
    }
  }

  // Discard redo history
  _impl->history.erase(
      _impl->history.begin() + static_cast<std::ptrdiff_t>(_impl->cursor),
      _impl->history.end());

  cmd->execute();

  _impl->history.push_back(std::move(cmd));
  _impl->cursor = _impl->history.size();

  // Trim oldest entries if over limit
  if (_impl->history.size() > kMaxHistory) {
    _impl->history.pop_front();
    _impl->cursor = _impl->history.size();
  }

  _impl->notifyHistoryChanged();
}

void PhCommandServer::undo() {
  if (!canUndo())
    return;
  --_impl->cursor;
  _impl->history[_impl->cursor]->undo();
  _impl->notifyHistoryChanged();
}

void PhCommandServer::redo() {
  if (!canRedo())
    return;
  _impl->history[_impl->cursor]->execute();
  ++_impl->cursor;
  _impl->notifyHistoryChanged();
}

bool PhCommandServer::canUndo() const { return _impl->cursor > 0; }

bool PhCommandServer::canRedo() const {
  return _impl->cursor < _impl->history.size();
}

void PhCommandServer::beginGroup(std::string_view name) {
  _impl->groupStack.push(std::make_unique<PhCommandGroup>(std::string(name)));
}

void PhCommandServer::endGroup() {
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
    _impl->history.erase(
        _impl->history.begin() + static_cast<std::ptrdiff_t>(_impl->cursor),
        _impl->history.end());
    _impl->history.push_back(std::move(group));
    _impl->cursor = _impl->history.size();

    if (_impl->history.size() > kMaxHistory) {
      _impl->history.pop_front();
      _impl->cursor = _impl->history.size();
    }

    _impl->notifyHistoryChanged();
  }
}

void PhCommandServer::clear() {
  while (!_impl->groupStack.empty())
    _impl->groupStack.pop();
  _impl->history.clear();
  _impl->cursor = 0;
  _impl->notifyHistoryChanged();
}

size_t PhCommandServer::getCursorPosition() const { return _impl->cursor; }

std::vector<std::string> PhCommandServer::getHistoryNames() const {
  std::vector<std::string> names;
  names.reserve(_impl->history.size());
  for (const auto &cmd : _impl->history)
    names.push_back(cmd->getName());
  return names;
}

size_t PhCommandServer::addHistoryChangedCallback(std::function<void()> cb) {
  const size_t id = _impl->nextCallbackId++;
  _impl->historyCallbacks.emplace(id, std::move(cb));
  return id;
}

void PhCommandServer::removeHistoryChangedCallback(size_t id) {
  _impl->historyCallbacks.erase(id);
}
