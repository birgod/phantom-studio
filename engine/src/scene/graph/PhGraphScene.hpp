#pragma once

#include "graph/PhGraph.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhScene.hpp"

#include <memory>
#include <string>
#include <vector>

// A scene that is one graph, played while the project plays. What the graph
// is and does is PhGraph's; the scene gives it its file, its thread and its
// lifecycle.
class PH_API PhGraphScene : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphScene();
  ~PhGraphScene() override;

  PhGraphScene(const PhGraphScene &) = delete;
  PhGraphScene &operator=(const PhGraphScene &) = delete;
  PhGraphScene(PhGraphScene &&) = delete;
  PhGraphScene &operator=(PhGraphScene &&) = delete;

  PhGraph &graph();
  const PhGraph &graph() const;

  // Open on a Graph (PhMeta::EditedIn) rather than being a Graph Scene: it
  // shows the Graph's model and hands every edit back to it, and its file is
  // the Graph's, which holds the graph alone.
  bool editsGraph() const;
  bool editResource(std::shared_ptr<PhResource> resource) override;
  std::shared_ptr<PhResource> editedResource() const override;
  bool plays() const override { return !editsGraph(); }
  void formChanged(const PhArchive &form) override;

  PhGraphExecution execution() const;
  void setExecution(PhGraphExecution execution);

  bool saveToFile(const std::string &path) const override;
  PhArchive saveArchive() const override;
  bool loadFromFile(const std::string &path) override;
  // Puts what `archive`, a graph scene's file, says in this one.
  bool loadArchive(const PhArchive &archive);

  std::vector<PhObject *> collectObjects() const override;
  PhObject *standInFor(const PhTypeInfo &type) override;
  void previewExpressions() override;
  bool settleLinks(bool ifOthersChanged = false) override;
  std::vector<PhLinkEdit> takeLinkEdits() override;

protected:
  // Whose properties its file has beside the graph: a kind of its own says so.
  virtual PhTypeInfo *ownType() const;
  // The graph works them out, before its nodes run.
  std::vector<PhObject *> expressionObjects() const override { return {}; }
  void onSceneLoad() override;
  void onSceneUnload() override;
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;
};
