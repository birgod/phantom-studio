#pragma once

#include "command/graph/PhGraphEditCommand.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphPort.hpp"

#include <algorithm>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Links two ports as one undoable step. Endpoints are stored by id so the
// command survives across undo/redo even as objects are reconstructed.
class PhConnectGraphCommand : public PhGraphEditCommand {
  std::string _fromId;
  std::string _toId;
  std::vector<PhVector2f> _points;
  std::shared_ptr<PhGraphConnection> _conn;
  // Connections displaced from a single-value input (restored on undo).
  std::vector<std::shared_ptr<PhGraphConnection>> _replaced;

public:
  PhConnectGraphCommand(PhGraph *scene, PhGraphPort *from, PhGraphPort *to,
                        std::string groupId = {})
      : PhGraphEditCommand(scene, std::move(groupId)),
        _fromId(from ? from->id() : std::string{}),
        _toId(to ? to->id() : std::string{}) {}

  // Where the wire goes on its way, given before it is made.
  void setPoints(std::vector<PhVector2f> points) {
    _points = std::move(points);
  }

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
        for (auto *c : container->connections())
          if (c->toPort() == to)
            _replaced.push_back(container->detachConnection(c));
      _conn = std::make_shared<PhGraphConnection>(from, to);
      _conn->setPoints(_points);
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

  std::string name() const override { return "Connect"; }

  std::string whyNot() const override {
    if (_conn)
      return {}; // made once: a redo puts it back
    if (const std::string why = PhGraphEditCommand::whyNot(); !why.empty())
      return why;
    auto *s = _scene.get();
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
          "{} {} does not take {} {}", to->name(),
          to->isExec() ? std::string("exec") : to->dataType(), from->name(),
          from->isExec() ? std::string("exec") : from->dataType());
    return "those two ports cannot be connected";
  }

  PhGraphConnection *connection() const { return _conn.get(); }
};
