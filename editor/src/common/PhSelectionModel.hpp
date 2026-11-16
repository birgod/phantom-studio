#pragma once

#include "common/PhEditorApi.hpp"
#include "common/PhSelectionSet.hpp"

#include <QObject>
#include <span>
#include <string>
#include <vector>

// Editor-wide selection hub. One current selection shared by every panel that
// can pick or display an item (outliner, 2D/3D viewports, graph canvas,
// inspector). Each participant reports user picks via pick() and reflects the
// current selection by reacting to changed(). Routing every participant through
// this single object replaces the previous N×N web of per-pair signals.
//
// The selection is a set of objects of one kind in one scene, plus the active
// one (what the Property panel shows, where the gizmo sits). Keeping the set
// homogeneous lets every operation on it (delete, duplicate, transform) assume
// its members are alike: a pick of another kind or scene replaces the set.
//
// changed() is idempotent: re-selecting the current set does not ask
// reflectors to update their highlight again. activated() still fires for every
// selection request so content views can restore an item whose presentation was
// temporarily replaced without changing the shared selection.
class PH_EDITOR_API PhSelectionModel : public QObject {
  Q_OBJECT

public:
  // A node is one of any kind (a 3D node, a layer, a 2D node): the scene says
  // which, since a scene holds one kind.
  enum class Kind { None, Scene, Node, GraphNode };
  Q_ENUM(Kind)

  struct Selection {
    Kind kind = Kind::None;
    // IDs are the selection payload; consumers resolve live objects through
    // SceneServer / runtime context.
    std::string sceneId;
    PhSelectionSet objects;

    const std::string &activeId() const { return objects.active(); }
    const std::vector<std::string> &objectIds() const { return objects.ids(); }
    bool contains(std::string_view objectId) const {
      return objects.contains(objectId);
    }
    bool operator==(const Selection &) const = default;
    bool isForSceneId(const std::string &candidateSceneId) const;
  };

  explicit PhSelectionModel(QObject *parent = nullptr) : QObject(parent) {}

  const Selection &current() const { return _current; }
  const std::string &activeId() const { return _current.activeId(); }
  const std::string &sceneId() const { return _current.sceneId; }
  Kind kind() const { return _current.kind; }
  bool isForSceneId(const std::string &sceneId) const {
    return _current.isForSceneId(sceneId);
  }

  void select(Selection selection);
  void selectSceneId(const std::string &sceneId);
  bool selectObjectId(Kind kind, const std::string &objectId,
                      const std::string &sceneId);
  // Combine `objectIds` with the current set. Replacing with nothing selects
  // the scene itself (a click on empty space); adding nothing changes nothing.
  void pick(Kind kind, const std::string &sceneId,
            std::span<const std::string> objectIds, PhSelectOp op);
  // Shift+click in a list: from the anchor to `objectId` along `order`, the
  // ids of the same kind and scene in the order the rows are shown.
  void pickRange(Kind kind, const std::string &sceneId,
                 const std::string &objectId,
                 std::span<const std::string> order, bool additive);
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
  // The set a pick of `kind` in `sceneId` builds on: the current one when it
  // holds the same kind of object in the same scene, otherwise an empty one.
  Selection base(Kind kind, const std::string &sceneId) const;

  Selection _current;
};
