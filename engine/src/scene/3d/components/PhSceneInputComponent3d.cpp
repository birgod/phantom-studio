#include "scene/3d/components/PhSceneInputComponent3d.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhPictureFeed.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneWiring.hpp"

#include <algorithm>
#include <utility>

struct PhSceneInputComponent3d::Impl {
  PhVector2i resolution{1920, 1080};
  std::string wiredTo;
  std::string lookedIn; // the scene it asked as an input of
  // What is shown, and what is to be as soon as there is a picture of it.
  PhPictureFeed shown;
  PhPictureFeed coming;
  bool isAnother = false;

  std::shared_ptr<PhMesh3dResource> quad;
  std::shared_ptr<PhUnlitMaterial3dResource> material;
  bool gpuReady = false;

  // A texture that lives as long as the feed it is of.
  static std::shared_ptr<PhTextureResource>
  textureOf(const PhPictureFeed &feed) {
    auto held = std::make_shared<PhPictureFeed>(feed);
    PhTextureResource *texture = held->texture();
    return texture ? std::shared_ptr<PhTextureResource>(held, texture)
                   : nullptr;
  }
};

PhSceneInputComponent3d::PhSceneInputComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhSceneInputComponent3d::~PhSceneInputComponent3d() {
  if (!_impl->lookedIn.empty())
    PhSceneWiring::leave(_impl->lookedIn, id());
}

void PhSceneInputComponent3d::setResolution(const PhVector2i &resolution) {
  const PhVector2i sane(std::clamp(resolution.x(), 1, 8192),
                        std::clamp(resolution.y(), 1, 8192));
  if (sane.x() == _impl->resolution.x() && sane.y() == _impl->resolution.y())
    return;
  _impl->resolution = sane;
  notifyPropertyChanged("resolution");
}
PhVector2i PhSceneInputComponent3d::resolution() const {
  return _impl->resolution;
}

std::string PhSceneInputComponent3d::wiredTo() const { return _impl->wiredTo; }

bool PhSceneInputComponent3d::hasLiveContent() const {
  const PhTextureResource *texture = _impl->shown.texture();
  return _impl->isAnother || (texture && texture->isDrawnAnew());
}

void PhSceneInputComponent3d::onUpdateContent() {
  Impl &impl = *_impl;
  const PhNode3d *owner = node();
  const PhScene *scene = owner ? owner->scene() : nullptr;
  if (!scene)
    return;
  const std::string &sceneId = scene->id();
  if (impl.lookedIn != sceneId) {
    if (!impl.lookedIn.empty())
      PhSceneWiring::leave(impl.lookedIn, id());
    impl.lookedIn = sceneId;
  }
  PhScenePicture wanted =
      PhSceneWiring::look(sceneId, id(),
                          impl.shown.hasFrame() ? impl.shown.picture
                                                : PhScenePicture{})
          .value_or(PhScenePicture{});
  if (std::exchange(impl.wiredTo, wanted.label) != wanted.label)
    notifyPropertyChanged("wiredTo");
  // A scene cannot be drawn with its own picture.
  if (wanted.sceneId == sceneId)
    wanted = {};

  const PhTextureResource *before = impl.shown.texture();
  const auto seek = [&](PhPictureFeed &feed) {
    feed.seek(impl.resolution.x(), impl.resolution.y(), /*background=*/true);
  };
  if (wanted.isEmpty()) {
    impl.shown = {};
    impl.coming = {};
  } else if (impl.shown.picture.isSame(wanted)) {
    impl.coming = {};
    impl.shown.picture = wanted;
    seek(impl.shown);
  } else {
    if (!impl.coming.picture.isSame(wanted))
      impl.coming = {.picture = wanted};
    seek(impl.coming);
    if (impl.coming.hasFrame() || !before)
      impl.shown = std::exchange(impl.coming, {});
  }
  const PhTextureResource *now = impl.shown.texture();
  impl.isAnother = now != before;
  if (impl.material && impl.isAnother)
    impl.material->setBaseColorMap(Impl::textureOf(impl.shown));
}

bool PhSceneInputComponent3d::ensureGpu() {
  if (_impl->gpuReady)
    return true;
  if (!_impl->quad) {
    _impl->quad = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeQuadGeometry());
    _impl->material = std::make_shared<PhUnlitMaterial3dResource>();
    _impl->material->setBaseColorMap(Impl::textureOf(_impl->shown));
  }
  // Again until there is a device.
  _impl->quad->prepareGpuResources();
  _impl->gpuReady = _impl->quad->vertexBuffer() && _impl->quad->indexBuffer();
  return _impl->gpuReady;
}

void PhSceneInputComponent3d::render3d(const PhRender3dContext &context) {
  // Without a picture the material would draw a white square.
  const PhTextureResource *texture = _impl->shown.texture();
  const PhGpuTexture *picture = texture ? texture->gpuTexture() : nullptr;
  if (!picture || !picture->isValid() || !ensureGpu())
    return;

  const auto *owner = node();
  const PhMatrix4f model =
      owner ? owner->worldMatrix() : PhMatrix4f::Identity();
  PhMaterialRenderContext ctx;
  ctx.mvp = context.viewProjection * model;
  ctx.modelMatrix = model;
  ctx.cameraPosition = context.cameraPosition;
  ctx.time = context.time;
  ctx.fog = context.fog;
  ctx.sampleCount = context.sampleCount;

  const PhMesh3dResource::View quad = _impl->quad->view();
  auto *vertices = quad.vertexBuffer();
  auto *indices = quad.indexBuffer();
  if (!vertices || !indices)
    return;
  ctx.vertexLayout = quad.vertexLayout();
  PhGpuCommandBuffer &cb = context.commandBuffer;
  cb.bindVertexBuffer(0, *vertices, 0);
  cb.bindIndexBuffer(*indices, 0, false);
  if (_impl->material->bind(cb, ctx))
    cb.drawIndexed(_impl->quad->indexCount(), 1, 0, 0, 0);
}

void PhSceneInputComponent3d::onStop() {
  _impl->quad.reset();
  _impl->material.reset();
  _impl->gpuReady = false;
}

void PhSceneInputComponent3d::onUnload() {
  if (!_impl->lookedIn.empty())
    PhSceneWiring::leave(_impl->lookedIn, id());
  _impl->lookedIn.clear();
  _impl->wiredTo.clear();
  _impl->shown = {};
  _impl->coming = {};
  _impl->isAnother = false;
  onStop();
}

PH_REGISTRATION {
  using Input = PhSceneInputComponent3d;
  PhType<Input>("SceneInputComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Scene Input")
      .typeMeta(PhMeta::PresetCategory, "3D")
      .typeMeta(PhMeta::Description,
                "A screen that shows the picture of another scene a Scene Flow "
                "wires to it: a pin of the node's name on the scene, inside a "
                "Scene State. The node's scale gives it its shape.")
      .readOnlyProperty("wiredTo", &Input::wiredTo)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What it is wired to now, \"Scene / Canvas\"; empty for nothing.")
      .property("resolution", &Input::resolution, &Input::setResolution)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description,
            "How large a camera's picture is drawn. A canvas has its own "
            "size.");
}