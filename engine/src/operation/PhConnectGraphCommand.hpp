#pragma once

#include "PhCommand.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhRef.hpp"
#include <algorithm>
#include <memory>
#include <string>

// Links two ports as one undoable step. Endpoints are stored by id so the
// command survives across undo/redo even as objects are reconstructed.
class PhConnectGraphCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  std::string _fromId;
  std::string _toId;
  std::shared_ptr<PhGraphConnection> _conn;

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
      _conn = std::make_shared<PhGraphConnection>(from, to);
    }
    s->addConnection(_conn);
  }

  void undo() override {
    if (auto *s = _scene.get())
      if (_conn)
        s->detachConnection(_conn.get());
  }

  std::string getName() const override { return "Connect"; }

  PhGraphConnection *connection() const { return _conn.get(); }
};
