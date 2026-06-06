#pragma once

#include "PhCommand.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphScene.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

// Removes a connection from a graph, restoring it on undo.
class PhDisconnectGraphCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  PhGraphConnection *_target;
  std::shared_ptr<PhGraphConnection> _conn;

public:
  PhDisconnectGraphCommand(PhGraphScene *scene, PhGraphConnection *conn)
      : _scene(scene), _target(conn) {}

  void execute() override {
    auto *s = _scene.get();
    if (!s)
      return;
    PhGraphConnection *c = _conn ? _conn.get() : _target;
    if (auto owned = s->detachConnection(c))
      _conn = std::move(owned);
  }

  void undo() override {
    if (auto *s = _scene.get())
      if (_conn)
        s->addConnection(_conn);
  }

  std::string getName() const override { return "Disconnect"; }
};
