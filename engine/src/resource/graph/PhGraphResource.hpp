#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"
#include "serialization/PhArchive.hpp"

#include <memory>
#include <string>

// A graph of the project, as a script is one: what one action does, written
// in nodes. It holds the model -- read from its .graph file, edited where it
// is open, written back on save -- and whoever plays it (a Graph node, a Graph
// component, a run) makes an instance of its own from it, so an edit reaches
// them before it is saved. The model is a saved form, not nodes: nodes made
// from it would take the ids of the graph open on it.
class PH_API PhGraphResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphResource();
  ~PhGraphResource() override;

  PhGraphResource(const PhGraphResource &) = delete;
  PhGraphResource &operator=(const PhGraphResource &) = delete;
  PhGraphResource(PhGraphResource &&) = delete;
  PhGraphResource &operator=(PhGraphResource &&) = delete;

  // The graph as PhGraphArchive saves it; null until there is one. Any thread.
  PhArchive model() const;
  // Its users follow (the version goes up); unsaved until saveSource. Any
  // thread. False when it is what the model is already.
  bool setModel(PhArchive model);

  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;
  // A rename moves the file: the model and any unsaved edits in it stay.
  void sourceMoved(const std::string &newPath) override;
  bool saveSource(const std::string &path = std::string());

  // What a new Graph's file holds (PhMeta::NewFile): one ready to start, its
  // Graph Input wired through stand-in work to its Graph Output.
  static std::string newFile(const std::string &variant);

protected:
  void onLoad() override;
  void onReload() override;
};
