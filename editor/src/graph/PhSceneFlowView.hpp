#pragma once

#include "common/PhEditorApi.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <string>
#include <vector>

class PhCommandServer;

// What a Scene Flow does, over the canvas it is drawn on: the state that is on
// and the one being made ready, how its wires are kept, what reaches the
// outputs, and -- inside a state -- where its scenes show each other's pictures
// of their own accord, which can be made into wires.
//
// Polled: it changes on other threads, at their rates.
class PH_EDITOR_API PhSceneFlowView : public QObject {
  Q_OBJECT
  // Whether the canvas shows a Scene Flow.
  Q_PROPERTY(bool available READ available NOTIFY changed)
  // {playing, stateId, state, nextId, next, phase, held, seconds, problem,
  // tallies: {state id: how often it was on, and for how long}}
  Q_PROPERTY(QVariantMap now READ now NOTIFY changed)
  // [{id, name}]
  Q_PROPERTY(QVariantList states READ states NOTIFY changed)
  // Of the wires shown that are at work: {connection id: {latest, text}}
  Q_PROPERTY(QVariantMap wires READ wires NOTIFY changed)
  // [{key, fromPort, toNode, text, canTurn, why}]: a picture a scene of the
  // state draws with that no wire gives it. `fromPort` and `toNode` are empty
  // where the canvas has no node for it.
  Q_PROPERTY(QVariantList found READ found NOTIFY changed)
  // What goes out (PhSceneFlowModel::outputRows).
  Q_PROPERTY(QVariantList outputs READ outputs NOTIFY changed)

public:
  explicit PhSceneFlowView(QObject *parent = nullptr);

  // What the canvas shows, as PhGraphModel has it.
  void setView(const std::string &flowId, PhCommandServer *commands,
               const QVariantList &breadcrumb, const QVariantList &nodes,
               const QVariantList &connections);
  // Called every so often while the canvas is there.
  void poll();

  bool available() const { return _available; }
  const QVariantMap &now() const { return _now; }
  const QVariantList &states() const { return _states; }
  const QVariantMap &wires() const { return _wires; }
  const QVariantList &found() const { return _found; }
  const QVariantList &outputs() const { return _outputs; }

  // Has the state on next, by its id; the flow plays.
  Q_INVOKABLE void goTo(const QString &stateId);
  // Makes it ready, and has it wait: until take, or letGo.
  Q_INVOKABLE void prepare(const QString &stateId);
  Q_INVOKABLE void take();
  Q_INVOKABLE void letGo();
  // Makes what was found into wires, as one step: the layers that show the
  // camera become Scene Inputs, which are wired to it here. By their keys; all
  // of them for none.
  Q_INVOKABLE void turnIntoWires(const QStringList &keys = {});
  Q_INVOKABLE void resetStats();

signals:
  void changed();
  // A scene that is not this one was edited: it is for a person to see and to
  // save. By its asset's path.
  void sceneEdited(const QString &path);

private:
  // A camera a scene shows, by both their assets.
  struct Link {
    QString key;
    std::string fromAsset, fromScene;
    std::string toAsset, toScene;
    std::string cameraId;
  };
  void refresh();
  bool turnIntoWire(const Link &link);

  std::string _flowId;
  PhCommandServer *_commands = nullptr;
  // The state or Always On that is shown from inside; empty at the top.
  QString _setId;
  QStringList _setScenes; // the ids of their assets
  QVariantList _nodes;
  QVariantList _connections;
  QElapsedTimer _sinceLooked;

  bool _available = false;
  QVariantMap _now;
  QVariantList _states;
  QVariantMap _wires;
  QVariantList _found;
  std::vector<Link> _links;
  // Why one could not be made into a wire, by its key, until something is
  // edited.
  QHash<QString, QString> _refused;
  size_t _refusedAt = 0; // PhCommandServer::cursorPosition
  QVariantList _outputs;
};
