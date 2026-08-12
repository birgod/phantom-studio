#pragma once

#include "PhEditorApi.hpp"
#include <QObject>
#include <string>

// Editor-wide selection hub. One current selection shared by every panel that
// can pick or display an item (outliner, 2D/3D viewports, graph canvas,
// inspector). Each participant reports user picks via select() and reflects the
// current selection by reacting to changed(). Routing every participant through
// this single object replaces the previous N×N web of per-pair signals.
//
// changed() is idempotent: re-selecting the current item does not ask
// reflectors to update their highlight again. activated() still fires for every
// selection request so content views can restore an item whose presentation was
// temporarily replaced without changing the shared selection.
class PH_EDITOR_API PhSelectionModel : public QObject {
  Q_OBJECT

public:
  enum class Kind { None, Scene, Node3d, Node2d, GraphNode };
  Q_ENUM(Kind)

  struct Selection {
    Kind kind = Kind::None;
    // IDs are the selection payload; consumers resolve live objects through
    // SceneServer / runtime context.
    std::string objectId;
    std::string sceneId;

    bool operator==(const Selection &) const = default;
    bool isForSceneId(const std::string &candidateSceneId) const;
  };

  explicit PhSelectionModel(QObject *parent = nullptr) : QObject(parent) {}

  const Selection &current() const { return _current; }
  const std::string &objectId() const { return _current.objectId; }
  const std::string &sceneId() const { return _current.sceneId; }
  Kind kind() const { return _current.kind; }
  bool isForSceneId(const std::string &sceneId) const {
    return _current.isForSceneId(sceneId);
  }

  void select(Selection selection);
  void selectSceneId(const std::string &sceneId);
  bool selectObjectId(Kind kind, const std::string &objectId,
                      const std::string &sceneId);
  // Select the object and additionally ask focusing reflectors (e.g. the graph
  // canvas) to frame it — used for outliner double-click "focus".
  void requestFocus(Kind kind, const std::string &objectId,
                    const std::string &sceneId);
  void clear() { select({}); }
  // Drop the selection if it belongs to a scene being closed, so reflectors
  // never dereference freed objects.
  void clearForSceneId(const std::string &sceneId);

signals:
  void changed(const Selection &selection);
  // A participant explicitly selected an item, including the current one.
  // Inspector-like consumers use this to restore content after another route
  // temporarily displayed something outside the shared scene selection.
  void activated(const Selection &selection);
  // A participant asked to focus/frame an item (outliner double-click). The
  // selection is updated too; reflectors that can frame respond.
  void focusRequested(const Selection &selection);

private:
  Selection _current;
};
