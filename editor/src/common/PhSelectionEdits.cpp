#include "common/PhSelectionEdits.hpp"

#include "PhEditor.hpp"
#include "common/PhSelectionModel.hpp"
#include <PhEngine.hpp>
#include <command/PhCommandServer.hpp>
#include <scene/PhSceneEdits.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>

#include <QClipboard>
#include <QGuiApplication>
#include <algorithm>
#include <functional>
#include <optional>

namespace {

PhSceneServer *sceneServer() {
  return PhEditor::engine().findSubsystem<PhSceneServer>();
}

PhCommandServer *commandServer() {
  return PhEditor::engine().findSubsystem<PhCommandServer>();
}

// Runs `task` on the scene's thread and waits, so its answer is here when this
// returns.
bool runOnScene(const std::string &sceneId,
                std::function<void(PhScene &)> task) {
  auto *scenes = sceneServer();
  auto runtime = scenes ? scenes->findRuntimeForSceneId(sceneId) : nullptr;
  if (!runtime || !runtime->runTaskSync(std::move(task)))
    return false;
  if (!runtime->isThreaded())
    runtime->flush();
  return true;
}

std::optional<PhSelectionModel::Kind> kindFor(const std::string &sceneId) {
  auto *scenes = sceneServer();
  const auto type = scenes ? scenes->findSceneTypeForId(sceneId) : std::nullopt;
  if (!type)
    return std::nullopt;
  switch (*type) {
  case PhScene::SceneType::Scene3D:
  case PhScene::SceneType::Scene2D:
  case PhScene::SceneType::SceneComposite:
    return PhSelectionModel::Kind::Node;
  case PhScene::SceneType::SceneGraph:
    return PhSelectionModel::Kind::GraphNode;
  case PhScene::SceneType::Custom:
    break;
  }
  return std::nullopt;
}

QString clipboardText() {
  auto *clipboard = QGuiApplication::clipboard();
  return clipboard ? clipboard->text() : QString{};
}

} // namespace

std::vector<std::string>
PhSelectionEdits::selectedIn(const std::string &sceneId) const {
  if (!_selection)
    return {};
  const auto &current = _selection->current();
  if (!current.isForSceneId(sceneId) ||
      current.kind == PhSelectionModel::Kind::Scene)
    return {};
  return current.objectIds();
}

std::vector<std::string>
PhSelectionEdits::targetsFor(const std::string &sceneId,
                             const std::string &objectId) const {
  auto selected = selectedIn(sceneId);
  if (std::ranges::find(selected, objectId) != selected.end())
    return selected;
  return {objectId};
}

bool PhSelectionEdits::remove(const std::string &sceneId,
                              std::span<const std::string> ids) {
  size_t removed = 0;
  const std::vector<std::string> targets(ids.begin(), ids.end());
  runOnScene(sceneId, [&](PhScene &scene) {
    removed = phDeleteSceneObjects(scene, commandServer(), targets);
  });
  // What was selected is gone; the scene it was in is what is left.
  if (removed > 0 && _selection)
    _selection->selectSceneId(sceneId);
  return removed > 0;
}

std::vector<std::string>
PhSelectionEdits::duplicate(const std::string &sceneId,
                            std::span<const std::string> ids) {
  std::vector<std::string> copies;
  const std::vector<std::string> targets(ids.begin(), ids.end());
  runOnScene(sceneId, [&](PhScene &scene) {
    copies = phDuplicateSceneObjects(scene, commandServer(), targets);
  });
  if (!copies.empty())
    select(sceneId, copies);
  return copies;
}

bool PhSelectionEdits::copy(const std::string &sceneId,
                            std::span<const std::string> ids) {
  std::string text;
  const std::vector<std::string> targets(ids.begin(), ids.end());
  runOnScene(sceneId, [&](PhScene &scene) {
    text = phCopySceneObjects(scene, targets);
  });
  auto *clipboard = QGuiApplication::clipboard();
  if (text.empty() || !clipboard)
    return false;
  clipboard->setText(QString::fromStdString(text));
  return true;
}

bool PhSelectionEdits::cut(const std::string &sceneId,
                           std::span<const std::string> ids) {
  return copy(sceneId, ids) && remove(sceneId, ids);
}

bool PhSelectionEdits::canPaste(const std::string &sceneId) const {
  auto *scenes = sceneServer();
  const auto type = scenes ? scenes->findSceneTypeForId(sceneId) : std::nullopt;
  return type && phCanPasteSceneObjects(*type, clipboardText().toStdString());
}

std::vector<std::string> PhSelectionEdits::paste(const std::string &sceneId,
                                                 const std::string &parentId,
                                                 const std::string &afterId) {
  const std::string text = clipboardText().toStdString();
  std::vector<std::string> pasted;
  runOnScene(sceneId, [&](PhScene &scene) {
    pasted =
        phPasteSceneObjects(scene, commandServer(), text, parentId, afterId);
  });
  if (!pasted.empty())
    select(sceneId, pasted);
  return pasted;
}

std::vector<std::string>
PhSelectionEdits::pasteBesideSelection(const std::string &sceneId) {
  const std::string active =
      selectedIn(sceneId).empty() ? std::string{} : _selection->activeId();
  std::string parentId;
  if (!active.empty())
    runOnScene(sceneId, [&](PhScene &scene) {
      parentId = phSceneObjectParentId(scene, active);
    });
  return paste(sceneId, parentId, active);
}

void PhSelectionEdits::selectAll(const std::string &sceneId) {
  std::vector<std::string> ids;
  runOnScene(sceneId,
             [&](PhScene &scene) { ids = phSelectableSceneObjects(scene); });
  select(sceneId, ids);
}

void PhSelectionEdits::select(const std::string &sceneId,
                              std::span<const std::string> ids) {
  if (!_selection)
    return;
  if (const auto kind = kindFor(sceneId))
    _selection->pick(*kind, sceneId, ids, PhSelectOp::Replace);
}
