#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <algorithm>
#include <format>
#include <memory>
#include <string>
#include <utility>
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
  std::string _groupId; // container that owns the new connection

public:
  PhConnectGraphCommand(PhGraphScene *scene, PhGraphPort *from, PhGraphPort *to,
                        std::string groupId = {})
      : _scene(scene), _fromId(from ? from->getId() : std::string{}),
        _toId(to ? to->getId() : std::string{}), _groupId(std::move(groupId)) {}

  void execute() override {
    auto *s = _scene.get();
    auto *container = s ? s->containerForGroup(_groupId) : nullptr;
    if (!s || !container)
      return;
    if (!_conn) {
      auto *from = s->findPort(_fromId);
      auto *to = s->findPort(_toId);
      if (from && to && from->isInput() && to->isOutput())
        std::swap(from, to);
      if (!PhGraphContainer::canConnect(from, to))
        return;
      // A single-value input keeps only the most recent connection; the
      // existing ones are displaced. An exec input holds no value, so pulses
      // from every wire reach it.
      if (!to->allowsMultipleConnections() && !to->isExec())
        for (auto *c : container->getConnections())
          if (c->toPort() == to)
            _replaced.push_back(container->detachConnection(c));
      _conn = std::make_shared<PhGraphConnection>(from, to);
    } else {
      for (auto &c : _replaced)
        container->detachConnection(c.get());
    }
    container->addConnection(_conn);
  }

  void undo() override {
    auto *s = _scene.get();
    auto *container = s ? s->containerForGroup(_groupId) : nullptr;
    if (!s || !container || !_conn)
      return;
    container->detachConnection(_conn.get());
    for (auto &c : _replaced)
      container->addConnection(c);
  }

  std::string getName() const override { return "Connect"; }

  std::string whyNot() const override {
    if (_conn)
      return {}; // made once: a redo puts it back
    auto *s = _scene.get();
    if (!s || !s->containerForGroup(_groupId))
      return "no such graph";
    auto *from = s->findPort(_fromId);
    auto *to = s->findPort(_toId);
    if (!from || !to)
      return "no such port";
    if (from->isInput() && to->isOutput())
      std::swap(from, to);
    if (PhGraphContainer::canConnect(from, to))
      return {};
    if (from->kind() != to->kind() || from->dataType() != to->dataType())
      return std::format(
          "{} {} does not take {} {}", to->getName(),
          to->isExec() ? std::string("exec") : to->dataType(), from->getName(),
          from->isExec() ? std::string("exec") : from->dataType());
    return "those two ports cannot be connected";
  }

  PhGraphConnection *connection() const { return _conn.get(); }
};
