#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <memory>
#include <string>

// Removes a connection from a graph, restoring it on undo.
class PhDisconnectGraphCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  PhGraphConnection *_target;
  std::shared_ptr<PhGraphConnection> _conn;
  std::string _groupId; // container that owns the connection

public:
  PhDisconnectGraphCommand(PhGraphScene *scene, PhGraphConnection *conn,
                           std::string groupId = {})
      : _scene(scene), _target(conn), _groupId(std::move(groupId)) {}

  void execute() override {
    auto *s = _scene.get();
    auto *container = s ? s->containerForGroup(_groupId) : nullptr;
    if (!s || !container)
      return;
    PhGraphConnection *c = _conn ? _conn.get() : _target;
    if (auto owned = container->detachConnection(c))
      _conn = std::move(owned);
  }

  void undo() override {
    auto *s = _scene.get();
    auto *container = s ? s->containerForGroup(_groupId) : nullptr;
    if (container && _conn)
      container->addConnection(_conn);
  }

  std::string getName() const override { return "Disconnect"; }
};
