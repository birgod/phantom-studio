#include "scene/PhDropServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetMeta.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhRef.hpp"
#include "core/PhString.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/nodes/graph/PhGraphPartNode.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "media/PhMediaPlayback.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeHandlerRegistry.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/3d/PhVolumeResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/graph/PhGeometryGraphResource.hpp"
#include "resource/graph/PhShaderFunctionResource.hpp"
#include "resource/media/PhMovieResource.hpp"
#include "resource/script/PhScriptResource.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "resource/texture/PhMediaTextureResource.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "resource/vector/PhLottieResource.hpp"
#include "resource/vector/PhSvgResource.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/components/PhSpriteComponent2d.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhFileImporter3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhModelComponent3d.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhObjectPreset.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhSceneCompositeArchive.hpp"
#include "scene/composite/components/PhLottieLayerComponent.hpp"
#include "scene/composite/components/PhMediaPlayerLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhSpriteLayerComponent.hpp"
#include "scene/composite/components/PhSvgLayerComponent.hpp"
#include "scene/prefab/PhPrefabServer.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "scripting/PhScriptHost.hpp"
#include "scripting/PhScriptingServer.hpp"

#include <algorithm>
#include <optional>

namespace {

// What a node of a graph can be: a graph that plays, or a part of shaders.
bool isGraphPart(const std::string &typeName) {
  return typeName == PhGraphLibrary::assetTypeFor({}) ||
         typeName ==
             PhGraphLibrary::assetTypeFor(PhShaderFunctionResource::kFamily);
}

// PhMeta::ShownBy of a type or of its bases.
std::string shownByOf(const std::string &typeName) {
  const PhTypeInfo *type = PhTypeRegistry::findType(typeName);
  return type ? type->inheritedMeta(PhMeta::ShownBy) : "";
}

bool endsWith(const std::string &s, const std::string &suffix) {
  return s.size() >= suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Whether a prefab is of layers, or of nodes in space; one that cannot be read
// is neither, and whoever takes it says why.
bool isPrefabOf(const std::string &path, bool isOfLayers) {
  if (!endsWith(path, ".prefab"))
    return false;
  auto *prefabs = PhEngine::instance().findSubsystem<PhPrefabServer>();
  const auto prefab =
      prefabs ? prefabs->find(PhFilePath::shorten(path)) : nullptr;
  if (!prefab || !prefab->error.empty())
    return true;
  return (prefab->root.value("__type", "") == "Layer") == isOfLayers;
}

std::string stemOf(const std::string &path) {
  return PhFilePath::toUtf8(PhFilePath::fromUtf8(path).stem());
}

// Lowercase file extension without the dot (empty if none).
std::string extensionOf(const std::string &path) {
  std::string ext = PhFilePath::toUtf8(PhFilePath::fromUtf8(path).extension());
  if (!ext.empty() && ext.front() == '.')
    ext.erase(ext.begin());
  ext = PhString::toLower(ext);
  return ext;
}

} // namespace

struct PhDropServer::Impl {
  PhTypeHandlerRegistry<Node3dFactory> factories3d;
  PhTypeHandlerRegistry<LayerFactory> factories2d;
  PhTypeHandlerRegistry<GraphNodeFactory> factoriesGraph;
};

PhDropOutcome::PhDropOutcome() = default;
PhDropOutcome::PhDropOutcome(PhDropOutcome &&) noexcept = default;
PhDropOutcome &PhDropOutcome::operator=(PhDropOutcome &&) noexcept = default;
PhDropOutcome::~PhDropOutcome() = default;

PhDropServer::PhDropServer() : _impl(std::make_unique<Impl>()) {}
PhDropServer::~PhDropServer() = default;

bool PhDropServer::initialize() { return true; }

void PhDropServer::finalize() {
  _impl->factories3d.clear();
  _impl->factories2d.clear();
  _impl->factoriesGraph.clear();
}

PhAssetServer *PhDropServer::assetServer() const {
  return PhEngine::instance().findSubsystem<PhAssetServer>();
}

PhResourceServer *PhDropServer::resourceServer() const {
  return PhEngine::instance().findSubsystem<PhResourceServer>();
}

void PhDropServer::register3d(const std::string &typeName,
                              Node3dFactory factory) {
  _impl->factories3d.bind(typeName, std::move(factory));
}

void PhDropServer::register2d(const std::string &typeName,
                              LayerFactory factory) {
  _impl->factories2d.bind(typeName, std::move(factory));
}

void PhDropServer::registerGraph(const std::string &typeName,
                                 GraphNodeFactory factory) {
  _impl->factoriesGraph.bind(typeName, std::move(factory));
}

bool PhDropServer::hasFileImporter3d(const std::string &extension) const {
  return PhFileImporter3dForExtension(extension) != nullptr;
}

std::unique_ptr<PhNode3d>
PhDropServer::importFile3d(const std::string &filePath) {
  auto *importer = PhFileImporter3dForExtension(extensionOf(filePath));
  if (!importer)
    return nullptr;
  PhDropPayload payload;
  payload.sourcePath = filePath;
  return importer->import(payload, *this);
}

std::shared_ptr<PhResource>
PhDropServer::resolveResource(const PhDropPayload &payload) {
  auto *rs = resourceServer();
  if (!rs)
    return nullptr;

  if (payload.kind == PhDropPayload::Kind::Object)
    return rs->findById(payload.objectId);

  auto *as = assetServer();
  if (!as)
    return nullptr;
  const PhAsset *asset = as->findByPath(payload.path);
  if (!asset)
    return nullptr;
  as->openAsset(payload.path);

  // A fragment names a published subresource when the asset publishes one
  // ("mesh:" / "mat:" / "tex:" of a 3D container). Fragments that name
  // something else about the asset -- a script's class row -- have no resource
  // of their own, and the asset's own resource is the answer. Asking the
  // server is what tells the two apart; a list of prefixes here would be a
  // second place to keep in step with what containers actually publish.
  if (!payload.fragment.empty())
    if (auto sub =
            rs->findById(PhSubAsset::makeId(asset->id, payload.fragment)))
      return sub;
  return rs->findById(asset->id);
}

// ---------------------------------------------------------------------------
// 3D
// ---------------------------------------------------------------------------
namespace {

std::shared_ptr<PhSceneContainer3dResource>
loadContainer(PhDropServer &self, const std::string &assetPath) {
  auto *rs = self.resourceServer();
  if (!rs)
    return nullptr;
  if (auto *as = self.assetServer()) {
    if (const PhAsset *asset = as->findByPath(assetPath)) {
      as->openAsset(assetPath);
      return std::dynamic_pointer_cast<PhSceneContainer3dResource>(
          rs->findById(asset->id));
    }
  }
  // Headless fallback: load the file directly into the resource server.
  auto container = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      rs->createInternal(assetPath, [&]() -> std::shared_ptr<PhResource> {
        return PhSceneContainer3dResource::createFor(assetPath);
      }));
  if (container && !container->isLoaded())
    container->loadSource(assetPath);
  if (container)
    container->publishInto(*rs);
  return container;
}

// Which class of a dropped script to attach: the slot's choice, or the only one
// the script defines. Nothing when the script defines none -- it does not
// compile, or has nothing the engine can host -- and that is still a drop:
// the component is created bound to the asset with no class, which is what
// makes the failure something the author can see and fix in place.
//
// Several classes with no choice made is the one rejection, because there is a
// right answer and only the user has it; the editor is expected to ask first.
std::optional<std::string>
scriptClassToAttach(const std::shared_ptr<PhScriptResource> &script,
                    const PhDropSlot &slot) {
  if (!slot.scriptClassName.empty())
    return slot.scriptClassName;
  auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
  if (!scripting)
    return std::string();
  const auto classes = scripting->classesOfScript(script);
  if (classes.size() > 1)
    return std::nullopt;
  return classes.empty() ? std::string() : classes.front().name;
}

std::shared_ptr<PhScriptResource>
scriptFromPayload(PhDropServer &server, const PhDropPayload &payload) {
  return std::dynamic_pointer_cast<PhScriptResource>(
      server.resolveResource(payload));
}

// ---------------------------------------------------------------------------
// 2D
// ---------------------------------------------------------------------------

// What a dropped picture is shown at when it cannot say: a live input before
// it opens, a texture fed from elsewhere. HD, the size such sources almost
// always are.
const PhVector2f kFallbackLayerSize(1920.0f, 1080.0f);

std::optional<PhVector2f> sizeOf(int width, int height) {
  if (width <= 0 || height <= 0)
    return std::nullopt;
  return PhVector2f(static_cast<float>(width), static_cast<float>(height));
}

std::optional<PhVector2f> mediaSize(const PhResource *media) {
  // Only a file knows its frame size before it is opened; a camera or a stream
  // finds out from its first frame.
  if (const auto *movie = dynamic_cast<const PhMovieResource *>(media))
    return sizeOf(movie->width(), movie->height());
  return std::nullopt;
}

std::optional<PhVector2f> textureSize(const PhTextureResource &texture,
                                      const PhAsset *asset) {
  if (const auto *image =
          dynamic_cast<const PhImageTextureResource *>(&texture)) {
    if (const auto pixels = image->image(); pixels && pixels->isValid())
      return sizeOf(pixels->width(), pixels->height());
    // Not decoded yet: the file the asset points at has the answer.
    PhImage file;
    if (asset && PhReadImage(PhAssetServer::resolveSource(*asset), file) &&
        file.isValid())
      return sizeOf(file.width(), file.height());
    return std::nullopt;
  }
  if (const auto *render =
          dynamic_cast<const PhRenderTextureResource *>(&texture))
    return sizeOf(render->width(), render->height());
  if (const auto *media =
          dynamic_cast<const PhMediaTextureResource *>(&texture))
    return mediaSize(media->source().get());
  return std::nullopt;
}

// A layer showing `source` -- a sprite for a texture, a player for a media
// input -- drawn by a renderer on the same node (the source/renderer split),
// and sized to the picture so it lands pixel for pixel.
std::unique_ptr<PhLayer> newLayer(const std::string &name,
                                  std::shared_ptr<PhLayerComponent> source,
                                  std::optional<PhVector2f> size) {
  auto node = std::make_unique<PhLayer>(name);
  node->setSize(size.value_or(kFallbackLayerSize));
  node->addComponent(std::move(source));
  node->addComponent(std::make_shared<PhRendererLayerComponent>());
  return node;
}

std::unique_ptr<PhLayer> layerFor(PhDropServer &server,
                                  const PhDropPayload &payload) {
  auto resource = server.resolveResource(payload);
  if (!resource)
    return nullptr;
  const PhAsset *asset = server.assetServer()
                             ? server.assetServer()->findByPath(payload.path)
                             : nullptr;
  // An object dragged from elsewhere has no file to be named after.
  const std::string name =
      payload.path.empty() ? resource->name() : stemOf(payload.path);

  if (auto texture = std::dynamic_pointer_cast<PhTextureResource>(resource)) {
    const auto size = textureSize(*texture, asset);
    auto sprite = std::make_shared<PhSpriteLayerComponent>();
    sprite->setTexture(PhRef<PhTextureResource>(std::move(texture)));
    return newLayer(name, std::move(sprite), size);
  }
  // A media input or a device with a picture: both are a player's source.
  if (auto *type = resource->typeInfo();
      type && PhMediaPlayback::isSourceType(type->name())) {
    const auto size = mediaSize(resource.get());
    auto player = std::make_shared<PhMediaPlayerLayerComponent>();
    player->setSource(PhRef<PhResource>(std::move(resource)));
    return newLayer(name, std::move(player), size);
  }
  if (auto picture = std::dynamic_pointer_cast<PhSvgResource>(resource)) {
    // Read now: the layer is as large as it says.
    picture->load();
    const PhVector2f size = picture->size();
    auto svg = std::make_shared<PhSvgLayerComponent>();
    svg->setPicture(PhRef<PhSvgResource>(std::move(picture)));
    return newLayer(name, std::move(svg),
                    size.x() > 0.0f ? std::optional(size) : std::nullopt);
  }
  if (auto animation = std::dynamic_pointer_cast<PhLottieResource>(resource)) {
    animation->load();
    const PhVector2f size = animation->size();
    auto lottie = std::make_shared<PhLottieLayerComponent>();
    lottie->setAnimation(PhRef<PhLottieResource>(std::move(animation)));
    return newLayer(name, std::move(lottie),
                    size.x() > 0.0f ? std::optional(size) : std::nullopt);
  }
  return nullptr;
}

} // namespace

PhDropOutcome PhDropServer::resolve(PhDropTarget target,
                                    const PhDropPayload &payload,
                                    const PhDropSlot &slot) {
  PhDropOutcome outcome;
  switch (target) {
  case PhDropTarget::PropertySlot: {
    auto resource = resolveResource(payload);
    if (!resource)
      return outcome;
    // The slot's declared type is enforced here so a drop and a picker choice
    // can never disagree about what fits.
    if (!slot.acceptedTypeName.empty()) {
      PhTypeInfo *type = resource->typeInfo();
      if (!type ||
          !PhTypeRegistry::isDerivedFrom(type->name(), slot.acceptedTypeName))
        return outcome;
    }
    outcome.resource = std::move(resource);
    return outcome;
  }

  case PhDropTarget::SceneGraph: {
    if (isGraphPart(payload.typeName)) {
      const PhAsset *asset =
          assetServer() ? assetServer()->findByPath(payload.path) : nullptr;
      if (!asset)
        return outcome;
      auto part = std::make_shared<PhGraphPartNode>();
      part->setName(stemOf(payload.path));
      part->setAsset(asset->id);
      outcome.graphNode = std::move(part);
      return outcome;
    }
    if (const auto *factory = _impl->factoriesGraph.find(payload.typeName))
      outcome.graphNode = (*factory)(payload, *this);
    return outcome;
  }

  case PhDropTarget::Component: {
    auto script = scriptFromPayload(*this, payload);
    if (!script)
      return outcome;
    const std::optional<std::string> className =
        scriptClassToAttach(script, slot);
    if (!className)
      return outcome;
    // A component with no class still needs a name, and the file's is the only
    // one anybody knows it by.
    const std::string name = className->empty() ? script->name() : *className;

    // An ordinary component with a script in its slot. There is no scripted
    // component class to make: any object can hold one.
    const auto attach = [&](PhObject &object) {
      PhScriptHost &host = PhScriptHost::ensure(object);
      host.setScriptAsset(PhRef<PhScriptResource>(script));
      host.setScriptClass(*className);
      object.setName(name);
    };

    auto component = phCreateComponentInstance<PhComponent>(
        slot.componentBase.empty() ? "Component3d" : slot.componentBase);
    if (!component)
      return outcome;
    attach(*component);
    outcome.component = std::move(component);
    return outcome;
  }

  case PhDropTarget::SceneComposite: {
    std::unique_ptr<PhLayer> node;
    if (endsWith(payload.path, ".prefab")) {
      node = std::make_unique<PhLayer>();
      if (!PhPrefabUse::place(*node, payload.path))
        node = PhSceneCompositeArchive::instantiatePrefab(payload.path);
    } else if (const auto *factory =
                   _impl->factories2d.find(payload.typeName)) {
      node = (*factory)(payload, *this);
    } else {
      // Built-in: a texture or a media input becomes a layer showing it.
      node = layerFor(*this, payload);
    }
    if (node && slot.hasPosition)
      node->setPosition(slot.position);
    outcome.node2d = std::move(node);
    return outcome;
  }

  case PhDropTarget::Scene2d: {
    // A texture becomes a sprite showing it, named after its file.
    auto texture =
        std::dynamic_pointer_cast<PhTextureResource>(resolveResource(payload));
    if (!texture)
      return outcome;
    auto node = std::make_unique<PhNode2d>(
        payload.path.empty() ? texture->name() : stemOf(payload.path));
    auto sprite = std::make_shared<PhSpriteComponent2d>();
    sprite->setTexture(PhRef<PhTextureResource>(std::move(texture)));
    node->addComponent(std::move(sprite));
    if (slot.hasPosition)
      node->setPosition(slot.position);
    outcome.node = std::move(node);
    return outcome;
  }

  case PhDropTarget::Scene3d:
    break;
  }

  // --- Scene3d ---
  if (endsWith(payload.path, ".prefab")) {
    outcome.node3d = std::make_unique<PhNode3d>();
    if (!PhPrefabUse::place(*outcome.node3d, payload.path))
      outcome.node3d = PhScene3dArchive::instantiatePrefab(payload.path);
    return outcome;
  }

  // Whole-file importers (a MuJoCo MJCF) take precedence over built-in
  // container handling: a raw file drop, and an imported .asset whose source
  // file one of them takes.
  {
    std::string importPath = payload.path;
    if (auto *as = assetServer()) {
      if (const PhAsset *asset = as->findByPath(payload.path);
          asset && !hasFileImporter3d(extensionOf(importPath)))
        importPath = PhAssetServer::resolveSource(*asset);
    }
    if (auto *importer =
            PhFileImporter3dForExtension(extensionOf(importPath))) {
      // Keep `path` on the asset so the importer can reach its published
      // subresources; the file it reads travels separately.
      PhDropPayload p = payload;
      p.sourcePath = importPath;
      outcome.node3d = importer->import(p, *this);
      return outcome;
    }
  }

  if (const auto *factory = _impl->factories3d.find(payload.typeName)) {
    outcome.node3d = (*factory)(payload, *this);
    return outcome;
  }

  // A resource a component shows (PhMeta::ShownBy): a node with that
  // component showing it, named after its file.
  if (const std::string shownBy = shownByOf(payload.typeName);
      !shownBy.empty()) {
    const auto words = PhString::split(shownBy, ' ');
    auto resource = words.size() == 2 ? resolveResource(payload) : nullptr;
    if (!resource)
      return outcome;
    auto node = std::make_unique<PhNode3d>(
        payload.path.empty() ? resource->name() : stemOf(payload.path));
    std::vector<std::string> shown{std::string(words[0])};
    // Of a geometry graph what it ends in: a geometry, a solid, or both.
    if (const auto graph =
            std::dynamic_pointer_cast<PhGeometryGraphResource>(resource);
        graph && PhGeometryGraphResource::hasSolid(graph->model())) {
      if (!PhGeometryGraphResource::hasGeometry(graph->model()))
        shown.clear();
      shown.push_back("SolidComponent3d");
    }
    // And of a volume that is a shape its surface.
    if (const auto volume =
            std::dynamic_pointer_cast<PhVolumeResource>(resource);
        volume && volume->isShape())
      shown = {"VolumeMeshComponent3d"};
    if (std::ranges::all_of(shown, [&](const std::string &component) {
          return node->createComponentWithProperties(
              component, {{std::string(words[1]), PhVariant(resource)}});
        })) {
      for (PhComponent *component : node->nodeComponents())
        component->onMadeNew();
      outcome.node3d = std::move(node);
    }
    return outcome;
  }

  // Built-in: a 3D scene container becomes either a single mesh node (when a
  // "mesh:<id>" fragment selects one primitive) or its full node hierarchy.
  auto container = loadContainer(*this, payload.path);
  if (!container || !container->isLoaded())
    return outcome;

  const std::string baseName = stemOf(payload.path);
  if (payload.fragment.rfind("mesh:", 0) == 0) {
    const std::string meshId = payload.fragment.substr(5);
    for (const auto &prim : container->primitives()) {
      if (prim.meshId != meshId)
        continue;
      auto node = std::make_unique<PhNode3d>(baseName);
      auto meshComp = std::make_shared<PhMeshComponent3d>();
      meshComp->setMesh(
          PhRef<PhMesh3dResource>(container->findMesh(prim.meshId)));
      node->addComponent(std::move(meshComp));
      auto mr = std::make_shared<PhMeshRendererComponent3d>();
      std::vector<std::shared_ptr<PhMaterial3dResource>> mats;
      if (auto m = container->findMaterial(prim.materialId))
        mats.push_back(std::move(m));
      mr->setMaterials(std::move(mats));
      node->addComponent(std::move(mr));
      node->transform().setScale(container->scale());
      outcome.node3d = std::move(node);
      return outcome;
    }
    return outcome;
  }
  // An asset's is one part, which follows the asset. A file that is no asset
  // has none to follow, and is the nodes that are in it.
  const auto *assets = assetServer();
  const PhAsset *asset = assets ? assets->findByPath(payload.path) : nullptr;
  outcome.node3d = asset && asset->id == container->id()
                       ? PhModelComponent3d::place(container)
                       : PhScene3dArchive::instantiateContainer(*container);
  // The root is the engine's, not the file's: it has no name of its own.
  if (outcome.node3d)
    outcome.node3d->setName(baseName);
  return outcome;
}

bool PhDropServer::canAccept(PhDropTarget target, const PhDropPayload &payload,
                             const PhDropSlot &slot) const {
  const bool hasSource = payload.kind == PhDropPayload::Kind::Object
                             ? !payload.objectId.empty()
                             : !payload.path.empty();
  if (!hasSource)
    return false;

  switch (target) {
  case PhDropTarget::PropertySlot:
    if (slot.acceptedTypeName.empty())
      return true;
    // The payload's declared type is enough to answer before loading anything;
    // resolve() re-checks the resolved resource.
    return payload.typeName.empty() ||
           PhTypeRegistry::isDerivedFrom(payload.typeName,
                                         slot.acceptedTypeName);

  case PhDropTarget::SceneGraph:
    return isGraphPart(payload.typeName) ||
           _impl->factoriesGraph.find(payload.typeName) != nullptr;

  case PhDropTarget::Component:
    // Answered from the declared type alone: compiling the script to count its
    // classes is resolve()'s job, not the hover feedback's.
    return PhTypeRegistry::isDerivedFrom(payload.typeName, "ScriptResource");

  case PhDropTarget::SceneComposite:
    return isPrefabOf(payload.path, true) ||
           _impl->factories2d.find(payload.typeName) != nullptr ||
           PhTypeRegistry::isDerivedFrom(payload.typeName, "TextureResource") ||
           PhTypeRegistry::isDerivedFrom(payload.typeName, "SvgResource") ||
           PhTypeRegistry::isDerivedFrom(payload.typeName, "LottieResource") ||
           PhMediaPlayback::isSourceType(payload.typeName);

  case PhDropTarget::Scene2d:
    return PhTypeRegistry::isDerivedFrom(payload.typeName, "TextureResource");

  case PhDropTarget::Scene3d:
    return isPrefabOf(payload.path, false) ||
           hasFileImporter3d(extensionOf(payload.path)) ||
           _impl->factories3d.find(payload.typeName) != nullptr ||
           !shownByOf(payload.typeName).empty() ||
           PhAssetTypes::describe(payload.typeName).isContainer;
  }
  return false;
}

PH_REGISTRATION {
  PhType<PhDropServer>("DropServer")
      .module("Scene")
      .base<PhSubsystem>()
      .method("hasFileImporter3d", &PhDropServer::hasFileImporter3d)
      .params({"extension"})
      .meta(PhMeta::ReadOnly);
}
