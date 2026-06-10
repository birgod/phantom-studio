#pragma once

#include "PhCommand.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhRef.hpp"
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

// Links two ports as one undoable step. Endpoints are stored by id so the
// command survives across undo/redo even as objects are reconstructed.
class PhConnectGraphCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  std::string _fromId;
  std::string _toId;
  std::shared_ptr<PhGraphConnection> _conn;
  // Connections displaced from a single-value input (restored on undo).
  std::vector<std::shared_ptr<PhGraphConnection>> _replaced;

public:
  PhConnectGraphCommand(PhGraphScene *scene, PhGraphPort *from, PhGraphPort *to)
      : _scene(scene), _fromId(from ? from->getId() : std::string{}),
        _toId(to ? to->getId() : std::string{}) {}

  void execute() override {
    auto *s = _scene.get();
    if (!s)
      return;
    if (!_conn) {
      auto *from = s->findPort(_fromId);
      auto *to = s->findPort(_toId);
      if (from && to && from->isInput() && to->isOutput())
        std::swap(from, to);
      if (!s->canConnect(from, to))
        return;
      // A single-value input keeps only the most recent connection; the
      // existing ones are displaced.
      if (!to->allowsMultipleConnections())
        for (auto *c : s->getConnections())
          if (c->toPort() == to)
            _replaced.push_back(s->detachConnection(c));
      _conn = std::make_shared<PhGraphConnection>(from, to);
    } else {
      for (auto &c : _replaced)
        s->detachConnection(c.get());
    }
    s->addConnection(_conn);
  }

  void undo() override {
    auto *s = _scene.get();
    if (!s || !_conn)
      return;
    s->detachConnection(_conn.get());
    for (auto &c : _replaced)
      s->addConnection(c);
  }

  std::string getName() const override { return "Connect"; }

  PhGraphConnection *connection() const { return _conn.get(); }
};
