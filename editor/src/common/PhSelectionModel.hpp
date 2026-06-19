#pragma once

#include <QObject>
#include <string>

class PhObject;
class PhScene;

// Editor-wide selection hub. One current selection shared by every panel that
// can pick or display an item (outliner, 2D/3D viewports, graph canvas,
// inspector). Each participant reports user picks via select() and reflects the
// current selection by reacting to changed(). Routing every participant through
// this single object replaces the previous N×N web of per-pair signals.
//
// select() is idempotent: re-selecting the current item emits nothing. That one
// guard is what breaks the feedback loops between participants, so reflectors
// can update their own highlight unconditionally without re-entrancy concerns.
class PhSelectionModel : public QObject {
  Q_OBJECT

public:
  enum class Kind { None, Scene, Node3d, Node2d, GraphNode };
  Q_ENUM(Kind)

  struct Selection {
    Kind kind = Kind::None;
    // Optional compatibility pointer for legacy pointer-based selects. ID
    // fields are the primary selection payload.
    PhObject *object = nullptr;
    // The scene that owns the selection, used to raise its viewport and to
    // discard the selection when that scene closes.
    PhScene *scene = nullptr;
    std::string objectId;
    std::string sceneId;

    bool operator==(const Selection &) const = default;
  };

  explicit PhSelectionModel(QObject *parent = nullptr) : QObject(parent) {}

  const Selection &current() const { return _current; }
  PhObject *object() const { return _current.object; }
  PhScene *scene() const { return _current.scene; }
  const std::string &objectId() const { return _current.objectId; }
  const std::string &sceneId() const { return _current.sceneId; }
  Kind kind() const { return _current.kind; }

  void select(Selection selection);
  void select(Kind kind, PhObject *object, PhScene *scene);
  bool selectById(Kind kind, const std::string &objectId, PhScene *scene);
  void clear() { select({}); }
  // Drop the selection if it belongs to a scene being closed, so reflectors
  // never dereference freed objects.
  void clearForScene(const PhScene *scene);

signals:
  void changed(const Selection &selection);

private:
  Selection _current;
};
