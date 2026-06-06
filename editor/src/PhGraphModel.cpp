#include "PhGraphModel.hpp"

#include <PhAddGraphNodeCommand.hpp>
#include <PhCommandServer.hpp>
#include <PhConnectGraphCommand.hpp>
#include <PhDisconnectGraphCommand.hpp>
#include <PhGraphConnection.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphPort.hpp>
#include <PhGraphScene.hpp>
#include <PhRemoveGraphNodeCommand.hpp>
#include <PhSetPropertyCommand.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>

#include <QPointer>
#include <QVariantMap>
#include <memory>

PhGraphModel::PhGraphModel(QObject *parent) : QObject(parent) {}

PhGraphModel::~PhGraphModel() {
  if (_cs && _historyCallbackId)
    _cs->removeHistoryChangedCallback(_historyCallbackId);
}

void PhGraphModel::setScene(PhGraphScene *scene) {
  if (_scene == scene)
    return;
  _scene = scene;
  emit graphChanged();
}

void PhGraphModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _historyCallbackId)
    _cs->removeHistoryChangedCallback(_historyCallbackId);
  _cs = cs;
  _historyCallbackId = 0;
  if (_cs) {
    QPointer<PhGraphModel> guard(this);
    _historyCallbackId = _cs->addHistoryChangedCallback([guard]() {
      if (guard)
        QMetaObject::invokeMethod(guard, &PhGraphModel::refresh,
                                  Qt::QueuedConnection);
    });
  }
}

void PhGraphModel::refresh() { emit graphChanged(); }

namespace {
QVariantList portList(const std::vector<PhGraphPort *> &ports) {
  QVariantList out;
  for (auto *p : ports) {
    QVariantMap m;
    m["id"] = QString::fromStdString(p->getId());
    m["name"] = QString::fromStdString(p->getName());
    m["dataType"] = QString::fromStdString(p->dataType());
    out.append(m);
  }
  return out;
}
} // namespace

QVariantList PhGraphModel::nodes() const {
  QVariantList out;
  if (!_scene)
    return out;
  for (auto *n : _scene->getNodes()) {
    QVariantMap m;
    m["id"] = QString::fromStdString(n->getId());
    m["name"] = QString::fromStdString(n->getName());
    if (auto *ti = PhTypeRegistry::getType(&typeid(*n)))
      m["type"] = QString::fromStdString(ti->getName());
    m["x"] = n->position().x();
    m["y"] = n->position().y();
    m["inputs"] = portList(n->getInputs());
    m["outputs"] = portList(n->getOutputs());
    out.append(m);
  }
  return out;
}

QVariantList PhGraphModel::connections() const {
  QVariantList out;
  if (!_scene)
    return out;
  for (auto *c : _scene->getConnections()) {
    QVariantMap m;
    m["id"] = QString::fromStdString(c->getId());
    m["from"] = QString::fromStdString(c->fromPortId());
    m["to"] = QString::fromStdString(c->toPortId());
    out.append(m);
  }
  return out;
}

QStringList PhGraphModel::nodeCatalog() const {
  QStringList out;
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhGraphNode");
  if (!base)
    return out;
  if (!base->isAbstract() && base->getConstructorCount() > 0)
    out << "PhGraphNode";
  for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base))
    if (!ti->isAbstract() && ti->getConstructorCount() > 0)
      out << QString::fromStdString(ti->getName());
  out.removeDuplicates();
  return out;
}

QString PhGraphModel::addNode(const QString &typeName, qreal x, qreal y) {
  if (!_scene)
    return {};

  std::shared_ptr<PhGraphNode> node;
  if (PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName.toStdString())) {
    PhVariant v = ti->create(std::vector<PhVariant>{});
    if (auto sp = v.getObjectRef())
      node = std::static_pointer_cast<PhGraphNode>(sp);
  }
  if (!node)
    node = std::make_shared<PhGraphNode>(typeName.toStdString());

  // Base nodes ship without ports; give them a connectable default pair.
  if (node->getAllPorts().empty()) {
    node->addInput("in");
    node->addOutput("out");
  }
  node->setPosition({static_cast<float>(x), static_cast<float>(y)});

  PhGraphNode *raw = node.get();
  if (_cs)
    _cs->execute(
        std::make_unique<PhAddGraphNodeCommand>(_scene, std::move(node)));
  else
    raw = _scene->addNode(std::move(node));

  emit graphChanged();
  return raw ? QString::fromStdString(raw->getId()) : QString{};
}

void PhGraphModel::removeNode(const QString &id) {
  if (!_scene)
    return;
  auto *node = _scene->findNode(id.toStdString());
  if (!node)
    return;
  if (_cs)
    _cs->execute(std::make_unique<PhRemoveGraphNodeCommand>(_scene, node));
  else
    _scene->removeNode(node);
  emit graphChanged();
}

void PhGraphModel::setNodePosition(const QString &id, qreal x, qreal y) {
  if (!_scene)
    return;
  auto *node = _scene->findNode(id.toStdString());
  if (!node)
    return;
  PhVariant value(std::make_shared<PhVector2f>(static_cast<float>(x),
                                               static_cast<float>(y)));
  if (_cs)
    _cs->execute(
        std::make_unique<PhSetPropertyCommand>(node, "position", value));
  else
    node->setPosition({static_cast<float>(x), static_cast<float>(y)});
  emit graphChanged();
}

bool PhGraphModel::connectPorts(const QString &fromPortId,
                                const QString &toPortId) {
  if (!_scene)
    return false;
  auto *from = _scene->findPort(fromPortId.toStdString());
  auto *to = _scene->findPort(toPortId.toStdString());
  if (!from || !to)
    return false;
  // Normalize so the canvas may pass endpoints in either order.
  if (from->isInput() && to->isOutput())
    std::swap(from, to);
  if (!_scene->canConnect(from, to))
    return false;
  if (_cs)
    _cs->execute(std::make_unique<PhConnectGraphCommand>(_scene, from, to));
  else
    _scene->connect(from, to);
  emit graphChanged();
  return true;
}

void PhGraphModel::removeConnection(const QString &id) {
  if (!_scene)
    return;
  for (auto *c : _scene->getConnections()) {
    if (c->getId() == id.toStdString()) {
      if (_cs)
        _cs->execute(std::make_unique<PhDisconnectGraphCommand>(_scene, c));
      else
        _scene->removeConnection(c);
      emit graphChanged();
      return;
    }
  }
}
