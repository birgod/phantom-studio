#pragma once

#include "common/PhEditorApi.hpp"

#include <span>
#include <string>
#include <vector>

class PhSelectionModel;

// The edits every panel makes on scene objects -- the outliner's menu and
// keys, the viewports' keys: delete, duplicate, copy, cut, paste, select all.
// Each runs on the scene's own thread (PhSceneEdits) as one step to undo, and
// leaves the shared selection on what it made. The clipboard is the system's.
class PH_EDITOR_API PhSelectionEdits {
public:
  explicit PhSelectionEdits(PhSelectionModel *selection)
      : _selection(selection) {}

  // What an edit begun on `objectId` acts on: the whole selection when the
  // object is part of it, otherwise that object alone.
  std::vector<std::string> targetsFor(const std::string &sceneId,
                                      const std::string &objectId) const;
  // The selection, when it is objects of `sceneId`.
  std::vector<std::string> selectedIn(const std::string &sceneId) const;

  // The scene is selected afterwards. False when nothing went.
  bool remove(const std::string &sceneId, std::span<const std::string> ids);
  // The copies are selected afterwards.
  std::vector<std::string> duplicate(const std::string &sceneId,
                                     std::span<const std::string> ids);
  bool copy(const std::string &sceneId, std::span<const std::string> ids);
  bool cut(const std::string &sceneId, std::span<const std::string> ids);
  bool canPaste(const std::string &sceneId) const;
  // Under `parentId` (empty: the top level), right after `afterId` when given.
  // What was pasted is selected afterwards.
  std::vector<std::string> paste(const std::string &sceneId,
                                 const std::string &parentId,
                                 const std::string &afterId = {});
  // Paste beside the active object (after it, under its parent), or at the
  // top level when the scene itself is selected.
  std::vector<std::string> pasteBesideSelection(const std::string &sceneId);
  void selectAll(const std::string &sceneId);

private:
  void select(const std::string &sceneId, std::span<const std::string> ids);

  PhSelectionModel *_selection;
};
