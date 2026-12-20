#include "resource/graph/PhGraphResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "graph/nodes/time/PhTweenNode.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <mutex>

namespace {
// What the model is, without what belongs to its file or to whoever plays it:
// a Graph has no execution of its own.
void keepModelOnly(PhArchive &model) {
  model.remove(PhArchiveFile::VersionKey);
  model.remove("execution");
}
} // namespace

struct PhGraphResource::Impl {
  mutable std::mutex mutex;
  PhArchive model;
  std::string sourcePath;
};

PhGraphResource::PhGraphResource() : _impl(std::make_unique<Impl>()) {}

PhGraphResource::~PhGraphResource() = default;

PhArchive PhGraphResource::model() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model;
}

bool PhGraphResource::setModel(PhArchive model) {
  if (model.isObject())
    keepModelOnly(model);
  {
    std::lock_guard lock(_impl->mutex);
    if (model == _impl->model)
      return false;
    _impl->model = std::move(model);
  }
  markDirty();
  incrementVersion();
  return true;
}

const std::string &PhGraphResource::sourcePath() const {
  return _impl->sourcePath;
}

bool PhGraphResource::loadSource(const std::string &path) {
  _impl->sourcePath = PhFilePath::shorten(path);
  notifyPropertyChanged("sourcePath");
  onLoad();
  // The path is what this resource is now, whether or not a file answered:
  // putting the file back is all it takes.
  return true;
}

void PhGraphResource::sourceMoved(const std::string &newPath) {
  _impl->sourcePath = PhFilePath::shorten(newPath);
  notifyPropertyChanged("sourcePath");
}

bool PhGraphResource::saveSource(const std::string &path) {
  const std::string target = path.empty() ? _impl->sourcePath : path;
  if (target.empty())
    return false;
  const std::string file = PhFilePath::resolveString(target);
  if (!PhArchiveFile::write(file, model(), PhGraphArchive::formatFor(file)))
    return false;
  if (_impl->sourcePath != PhFilePath::shorten(target)) {
    _impl->sourcePath = PhFilePath::shorten(target);
    notifyPropertyChanged("sourcePath");
  }
  clearDirty();
  return true;
}

std::string PhGraphResource::newFile(const std::string &variant) {
  (void)variant;
  PhGraph graph;
  auto *from = graph.addNode(std::make_shared<PhGraphInputNode>());
  // Stands in for the work, until there is some.
  auto *work = graph.addNode(std::make_shared<PhTweenNode>());
  work->setPosition({320.0f, 0.0f});
  auto output = std::make_shared<PhGraphOutputNode>();
  output->setResults({"progress (number): 0 to 1"});
  output->setPosition({640.0f, 0.0f});
  auto *to = graph.addNode(std::move(output));
  graph.connect(from->findOutput("started"), work->findInput("in"));
  graph.connect(work->findOutput("done"), to->findInput("finish"));
  graph.connect(work->findOutput("progress"), to->findInput("progress"));
  PhArchive file = PhGraphArchive::saveGraph(graph);
  // As PhArchiveFile::write stamps every project file.
  file[PhArchiveFile::VersionKey] = PhArchive(PhArchiveFile::FormatVersion);
  return file.dump(PhArchive::Format::YAML);
}

void PhGraphResource::onLoad() {
  if (_impl->sourcePath.empty())
    return;
  const std::string file = PhFilePath::resolveString(_impl->sourcePath);
  // A new asset's file is empty: an empty graph, not a failure.
  if (PhFile::exists(file) && PhFile::size(file) == 0)
    return;
  std::optional<PhArchive> archive =
      PhArchiveFile::read(file, PhGraphArchive::formatFor(file));
  if (!archive || !archive->isObject()) {
    // The model stays as it was rather than half read.
    PH_LOG_WARN("Could not read {}; the graph is empty until it can be",
                _impl->sourcePath);
    return;
  }
  keepModelOnly(*archive);
  std::lock_guard lock(_impl->mutex);
  _impl->model = std::move(*archive);
}

void PhGraphResource::onReload() { onLoad(); }

PH_REGISTRATION {
  PhType<PhGraphResource>("GraphResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Graph")
      .type_meta(PhMeta::Description,
                 "What one action does, written in nodes: started, it goes "
                 "on frame by frame until its Graph Output finishes. Scenes, "
                 "Graph Scenes, other graphs, assistants and scripts use it.")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "graph")
      .type_meta(PhMeta::Creatable)
      // A .graph of its own: what is drawn is the file, as a script's text is.
      .type_meta(PhMeta::CreatesSourceFile)
      .type_meta(PhMeta::NewFile, "newFile")
      .type_meta(PhMeta::AssetEditor, "graph")
      .type_meta(PhMeta::EditedIn, "GraphScene")
      .type_meta(PhMeta::AssetIcon, "binary-tree")
      .type_meta(PhMeta::AssetColor, "#c586c0")
      .readonly_property("sourcePath", &PhGraphResource::sourcePath)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description, "The .graph file it is read from.")
      .static_method("newFile", &PhGraphResource::newFile)
      .params({"variant"})
      .meta(PhMeta::Internal)
      .meta(PhMeta::Description,
            "What a new Graph's file holds: one ready to start.");
}
