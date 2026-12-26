#pragma once

#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhCommand;
class PhCommandFollower;

// Gets work onto the thread a command belongs to and waits for it. A command is
// executed on the thread that owns what it edits -- a scene's runtime thread --
// but undo and redo arrive on whichever thread asks (the editor's, for Ctrl+Z),
// so they are replayed through this. Unlike phRunWhereOwned, a command does not
// name what it edits (a deleted node belongs to no scene), so the thread it was
// executed on stands for it.
using PhCommandDispatch = std::function<void(const std::function<void()> &)>;

// While it lives, commands executed on this thread are undone and redone
// through `dispatch`. A thread that owns objects holds one for as long as it
// runs.
class PH_API PhCommandDispatchScope {
public:
  explicit PhCommandDispatchScope(
      std::shared_ptr<const PhCommandDispatch> dispatch);
  ~PhCommandDispatchScope();
  PhCommandDispatchScope(const PhCommandDispatchScope &) = delete;
  PhCommandDispatchScope &operator=(const PhCommandDispatchScope &) = delete;

private:
  std::shared_ptr<const PhCommandDispatch> _previous;
};

// What PhCommandServer tells: where the history stands now.
struct PH_API PhHistoryChangedEvent {
  // How many commands are done (the rest are undone, to redo).
  int cursor = 0;
  int size = 0;
  bool isReplay = false; // by an undo or a redo
};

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

  // Asked after each new step what belongs to it besides (null for nobody).
  void setFollower(std::shared_ptr<PhCommandFollower> follower);
  std::shared_ptr<PhCommandFollower> follower() const;

  // Drops what was executed through `dispatch`, once the thread behind it will
  // run nothing more (its scene closed): it can no longer be undone or redone,
  // and what it holds -- a deleted node -- goes now, alongside the scene,
  // rather than whenever the history lets go of it, possibly after the
  // subsystems it holds onto. A step that also edited elsewhere keeps that.
  void forget(const PhCommandDispatch &dispatch);

  // History query
  size_t cursorPosition() const;
  std::vector<std::string> historyNames() const;

  // After any change to the history -- a command, an undo, a redo, a clear --
  // on the thread that made it.
  PhSignal<PhHistoryChangedEvent> &historyChanged();

private:
  // Runs an undo's or redo's command, then lets the next one in.
  void replay(const std::function<void()> &run);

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
