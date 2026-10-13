#pragma once

#include "PhApi.hpp"
#include "PhSubsystem.hpp"
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhCommand;

class PH_API PhCommandServer : public PhSubsystem {
public:
  PhCommandServer();
  ~PhCommandServer() override;

  bool initialize() override;
  void finalize() override;

  void execute(std::unique_ptr<PhCommand> cmd);
  void undo();
  void redo();
  bool canUndo() const;
  bool canRedo() const;

  // Group multiple commands into a single undo step
  void beginGroup(std::string_view name);
  void endGroup();

  void clear();

  // History query
  size_t getCursorPosition() const;
  std::vector<std::string> getHistoryNames() const;

  // Register a listener called after any history change. Returns an ID for removal.
  size_t addHistoryChangedCallback(std::function<void()> cb);
  void removeHistoryChangedCallback(size_t id);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// One undo step for everything executed while it lives, when an edit applies
// to more than one object (a multi-selection). A single object's command keeps
// its own name in the history.
class PhCommandGroupScope {
public:
  PhCommandGroupScope(PhCommandServer *server, size_t count,
                      std::string_view name)
      : _server(count > 1 ? server : nullptr) {
    if (_server)
      _server->beginGroup(name);
  }
  ~PhCommandGroupScope() {
    if (_server)
      _server->endGroup();
  }
  PhCommandGroupScope(const PhCommandGroupScope &) = delete;
  PhCommandGroupScope &operator=(const PhCommandGroupScope &) = delete;

private:
  PhCommandServer *_server;
};
