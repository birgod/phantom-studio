#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"
#include "serialization/PhArchive.hpp"

#include <memory>
#include <optional>
#include <string>

// An asset that is one node graph, edited in the graph editor: what one action
// does (PhGraphResource), how a surface looks (PhShaderGraphResource). It holds
// the model -- read from its file, edited where it is open, written back on
// save. The model is a saved form, not nodes: nodes made from it would take the
// ids of the graph open on it.
class PH_API PhGraphModelResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphModelResource();
  ~PhGraphModelResource() override;

  PhGraphModelResource(const PhGraphModelResource &) = delete;
  PhGraphModelResource &operator=(const PhGraphModelResource &) = delete;
  PhGraphModelResource(PhGraphModelResource &&) = delete;
  PhGraphModelResource &operator=(PhGraphModelResource &&) = delete;

  // The graph as PhGraphArchive saves it; null until there is one. Any thread.
  PhArchive model() const;
  // Its users follow (the version goes up); unsaved until saveSource. Any
  // thread. False when it is what the model is already.
  bool setModel(PhArchive model);

  // What its graph is made of (PhGraph::family).
  virtual std::string graphFamily() const { return {}; }

  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;
  // A rename moves the file: the model and any unsaved edits in it stay.
  void sourceMoved(const std::string &newPath) override;
  bool saveSource(const std::string &path = std::string());

protected:
  void onLoad() override;
  void onReload() override;
  // The model a file holds; nothing when it cannot be read. A graph's is its
  // saved form, that of code another (PhGlslShaderResource).
  virtual std::optional<PhArchive> readModel(const std::string &file) const;
  virtual bool writeModel(const std::string &file,
                          const PhArchive &model) const;
  // The model is another one: edited, or read from its file. On the thread that
  // did it.
  virtual void modelChanged() {}
};
