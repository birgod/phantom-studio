#include "graph/PhShaderNodePreviews.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhRef.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhShaderGraphCompiler.hpp>
#include <graph/run/PhGraphParts.hpp>
#include <graph/run/PhGraphRunServer.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhShaderFunctionResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <scene/3d/PhMaterial3dPreview.hpp>
#include <scene/composite/PhLayerShaderPreview.hpp>

#include <QElapsedTimer>
#include <utility>

namespace {

// Drawn at twice what the canvas shows it at, for screens that dense.
constexpr int kSize = 216;
constexpr int kLayerWidth = 384;
// Between pictures of one that moves on its own.
constexpr qint64 kLiveEveryMs = 100;
// All of them together, each time.
constexpr qint64 kSpareMs = 8;

bool allFor(const std::string &family, const PhArchive &container) {
  const PhArchive *nodes = container.find("nodes");
  if (!nodes || !nodes->isArray())
    return true;
  for (const PhArchive &node : nodes->elements()) {
    const PhTypeInfo *type = PhTypeRegistry::findType(node.value("__type", ""));
    if (!type || !PhGraph::takesNode(family, *type) || !allFor(family, node))
      return false;
  }
  return true;
}

// Which kind of graph shows a pin of this one: its own, or for a part that any
// kind may have, one that has all its nodes.
std::string shownIn(const PhGraphModelResource &graph) {
  const std::string family = graph.graphFamily();
  if (family != PhShaderFunctionResource::kFamily)
    return family;
  auto &runs = PhEditor::engine().getSubsystem<PhGraphRunServer>();
  const PhArchive model = phInlineParts(graph.model(), runs.library()).model;
  for (const char *each :
       {PhShaderGraphResource::kFamily, PhLayerShaderResource::kFamily})
    if (allFor(each, model))
      return each;
  return {};
}

} // namespace

struct PhShaderNodePreviews::Shown {
  std::string port;
  std::shared_ptr<PhCompiledGraphResource> graph;
  // Of a surface's graph.
  std::shared_ptr<PhGraphMaterial3dResource> material;
  std::shared_ptr<const PhShaderGraphProgram> drawn;
  QElapsedTimer sinceDrawn;
  std::shared_ptr<PhImage> picture;
};

PhShaderNodePreviews::PhShaderNodePreviews() = default;
PhShaderNodePreviews::~PhShaderNodePreviews() = default;

void PhShaderNodePreviews::setGraph(const std::string &assetId) {
  if (assetId == _assetId)
    return;
  _assetId = assetId;
  _shown.clear();
  auto *resources = PhEditor::engine().findSubsystem<PhResourceServer>();
  _graph = resources && !assetId.empty()
               ? std::dynamic_pointer_cast<PhGraphModelResource>(
                     resources->findById(assetId))
               : nullptr;
  _version = _graph ? _graph->version() : 0;
}

void PhShaderNodePreviews::show(const std::vector<Pin> &pins) {
  std::map<std::string, std::unique_ptr<Shown>> former = std::move(_shown);
  _shown.clear();
  if (!_graph)
    return;
  for (const Pin &pin : pins) {
    std::unique_ptr<Shown> shown;
    if (const auto known = former.find(pin.node); known != former.end())
      shown = std::move(known->second);
    if (!shown || shown->port != pin.port) {
      shown = std::make_unique<Shown>();
      shown->port = pin.port;
      follow(*shown);
    }
    _shown[pin.node] = std::move(shown);
  }
}

// Of the graph as it is now.
void PhShaderNodePreviews::follow(Shown &shown) {
  const std::string family = shownIn(*_graph);
  if (!shown.graph || shown.graph->graphFamily() != family) {
    shown.graph.reset();
    shown.material.reset();
    if (family == PhShaderGraphResource::kFamily) {
      auto surface = std::make_shared<PhShaderGraphResource>();
      shown.material = std::make_shared<PhGraphMaterial3dResource>();
      shown.material->setGraph(PhRef<PhShaderGraphResource>(surface));
      shown.graph = std::move(surface);
    } else if (family == PhLayerShaderResource::kFamily) {
      shown.graph = std::make_shared<PhLayerShaderResource>();
    } else {
      return;
    }
  }
  PhArchive model = _graph->model();
  if (!model.isObject())
    return;
  model[PhShaderGraphCompiler::Preview] = PhArchive(shown.port);
  shown.graph->setModel(std::move(model));
}

void PhShaderNodePreviews::poll() {
  if (!_graph || _shown.empty())
    return;
  if (const uint64_t version = _graph->version(); version != _version) {
    _version = version;
    for (const auto &[node, shown] : _shown)
      follow(*shown);
  }
  QElapsedTimer spent;
  spent.start();
  // Each in its turn, from the one after the last that was drawn.
  auto next = _shown.upper_bound(_drawnLast);
  for (size_t i = 0; i < _shown.size() && spent.elapsed() < kSpareMs; ++i) {
    if (next == _shown.end())
      next = _shown.begin();
    if (draw(*next->second))
      _drawnLast = next->first;
    ++next;
  }
}

bool PhShaderNodePreviews::draw(Shown &shown) {
  const auto program = shown.graph ? shown.graph->program() : nullptr;
  if (!program ||
      (program == shown.drawn &&
       !(program->usesTime && shown.sinceDrawn.elapsed() >= kLiveEveryMs)))
    return false;
  shown.drawn = program;
  shown.sinceDrawn.start();
  std::shared_ptr<PhImage> picture;
  if (shown.material) {
    auto &view = program->readsShape ? _ball : _flat;
    if (!view) {
      view = std::make_unique<PhMaterial3dPreview>();
      view->setFlat(!program->readsShape);
      // The numbers as they are.
      view->setToneMapping(PhToneMapping::None);
    }
    picture = view->render(shown.material, kSize);
  } else if (const auto layer =
                 std::dynamic_pointer_cast<PhLayerShaderResource>(
                     shown.graph)) {
    if (!_layer)
      _layer = std::make_unique<PhLayerShaderPreview>();
    picture = _layer->render(layer, kLayerWidth);
  }
  if (picture)
    shown.picture = std::move(picture);
  return true;
}

std::shared_ptr<const PhImage>
PhShaderNodePreviews::picture(const std::string &node) const {
  const auto found = _shown.find(node);
  return found == _shown.end() ? nullptr : found->second->picture;
}
