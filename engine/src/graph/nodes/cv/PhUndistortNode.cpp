#include "graph/nodes/cv/PhUndistortNode.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhLensCalibratorResource.hpp"
#include "resource/calibration/PhLensResource.hpp"

#include <algorithm>

struct PhUndistortNode::Impl {
  PhRef<PhResource> lens;
  float zoom = 0.0f;
  float focus = 0.0f;
  PhUndistortFit fit = PhUndistortFit::SameLens;
  PhUndistorter undistorter;
};

PhUndistortNode::PhUndistortNode() : _impl(std::make_unique<Impl>()) {
  setName("Undistort");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("image", "image");
  addOutput("error", "string");
}

PhUndistortNode::~PhUndistortNode() = default;

PhRef<PhResource> PhUndistortNode::lens() const { return _impl->lens; }

void PhUndistortNode::setLens(PhRef<PhResource> lens) {
  if (_impl->lens.shared() == lens.shared())
    return;
  _impl->lens = std::move(lens);
  notifyPropertyChanged("lens");
}

float PhUndistortNode::zoom() const { return _impl->zoom; }

void PhUndistortNode::setZoom(float zoom) {
  zoom = std::clamp(zoom, 0.0f, 1.0f);
  if (_impl->zoom == zoom)
    return;
  _impl->zoom = zoom;
  notifyPropertyChanged("zoom");
}

float PhUndistortNode::focus() const { return _impl->focus; }

void PhUndistortNode::setFocus(float focus) {
  focus = std::clamp(focus, 0.0f, 1.0f);
  if (_impl->focus == focus)
    return;
  _impl->focus = focus;
  notifyPropertyChanged("focus");
}

PhUndistortFit PhUndistortNode::fit() const { return _impl->fit; }

void PhUndistortNode::setFit(PhUndistortFit fit) {
  if (_impl->fit == fit)
    return;
  _impl->fit = fit;
  notifyPropertyChanged("fit");
}

std::string PhUndistortNode::lensOptions() const {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  if (!assets)
    return {};
  std::string choices;
  for (const PhAsset *asset : assets->allAssets()) {
    if (!asset || !asset->isValid() ||
        (asset->typeName != "LensCalibratorResource" &&
         asset->typeName != "LensResource"))
      continue;
    if (!choices.empty())
      choices += '\n';
    choices += asset->id + '\t' +
               (asset->originalName.empty() ? asset->id : asset->originalName);
  }
  return choices;
}

bool PhUndistortNode::readsRings() const {
  return dynamic_cast<PhLensResource *>(_impl->lens.get()) != nullptr;
}

void PhUndistortNode::process() {
  auto ins = inputs();
  auto outs = outputs();
  const std::shared_ptr<PhImage> picture =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();

  std::string error;
  PhCameraIntrinsics lens;
  PhResource *resource = _impl->lens.get();
  if (auto *calibrator = dynamic_cast<PhLensCalibratorResource *>(resource)) {
    lens = calibrator->intrinsics();
    if (!lens.isValid())
      error = "This Lens Calibrator has not solved yet.";
  } else if (auto *table = dynamic_cast<PhLensResource *>(resource)) {
    lens = table->intrinsicsAt(_impl->zoom, _impl->focus);
    if (!lens.isValid())
      error = "This Lens has nothing measured yet.";
  } else {
    error = "Choose a Lens Calibrator or a Lens.";
  }

  std::shared_ptr<PhImage> out;
  if (picture && error.empty()) {
    out = _impl->undistorter.apply(*picture, lens, _impl->fit);
    if (!out)
      error = "This picture cannot be read.";
  }
  if (outs.size() >= 2) {
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
    outs[1]->setValue(PhVariant(error));
  }
}

PH_REGISTRATION {
  PhType<PhUndistortNode>("UndistortNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .method("lensOptions", &PhUndistortNode::lensOptions)
      .meta(PhMeta::ReadOnly)
      .property("lens", &PhUndistortNode::lens, &PhUndistortNode::setLens)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::OptionsMethod, "lensOptions")
      .meta(PhMeta::Description,
            "A Lens Calibrator's answer, or a Lens read at its rings.")
      .property("zoom", &PhUndistortNode::zoom, &PhUndistortNode::setZoom)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::EditorVisibleWhen, "readsRings")
      .property("focus", &PhUndistortNode::focus, &PhUndistortNode::setFocus)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::EditorVisibleWhen, "readsRings")
      .readonly_property("readsRings", &PhUndistortNode::readsRings)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("fit", &PhUndistortNode::fit, &PhUndistortNode::setFit)
      .meta(PhMeta::Description,
            "SameLens keeps the focal length, so pixels near the middle do not "
            "move. Inside enlarges until nothing is empty. Whole reduces until "
            "nothing is lost.");
}
