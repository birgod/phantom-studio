#include "command/cv/PhPlacePhotoCamerasCommand.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "cv/PhStructureFromMotion.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/cv/PhPhotoReconstructionResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhSensorComponent3d.hpp"
#include "scene/PhSceneEdits.hpp"

#include <filesystem>

PhPlacePhotoCamerasCommand::PhPlacePhotoCamerasCommand(PhObject *procedure,
                                                       PhObject *target)
    : _procedure(procedure), _parent(dynamic_cast<PhNode3d *>(target)) {}

PhPlacePhotoCamerasCommand::~PhPlacePhotoCamerasCommand() = default;

void PhPlacePhotoCamerasCommand::execute() {
  PhNode3d *parent = _parent.get();
  if (!parent)
    return;
  if (!_node && !_placed.get()) {
    auto *photos =
        dynamic_cast<PhPhotoReconstructionResource *>(_procedure.get());
    if (!photos || !photos->hasResult()) {
      PH_LOG_WARN("Place Cameras: reconstruct first.");
      return;
    }
    const PhSfmReconstruction made = photos->result();
    const std::vector<std::string> names = photos->resultNames();
    _node = std::make_unique<PhNode3d>(
        phUniqueChildName(parent, photos->name().empty() ? std::string("Photos")
                                                         : photos->name()));
    _placed = PhRef<PhNode3d>(_node.get());
    // A component holds an asset as the resource server hands it out.
    std::shared_ptr<PhSensorSourceResource> device;
    if (auto *resources =
            PhEngine::instance().findSubsystem<PhResourceServer>())
      device = std::dynamic_pointer_cast<PhSensorSourceResource>(
          resources->findById(photos->id()));
    auto points = std::make_shared<PhSensorComponent3d>();
    points->setDevice(PhRef<PhSensorSourceResource>(device));
    points->setSensor("Points");
    _node->addComponent(std::move(points));
    for (const PhSfmView &view : made.views) {
      if (!view.placed || view.lens < 0 ||
          size_t(view.lens) >= made.lenses.size())
        continue;
      const std::string photo =
          size_t(view.photo) < names.size()
              ? std::filesystem::path(names[size_t(view.photo)]).stem().string()
              : "Photo " + std::to_string(view.photo + 1);
      auto camera =
          std::make_unique<PhNode3d>(phUniqueChildName(_node.get(), photo));
      // A view's pose is its camera's scene axes, which are a camera node's.
      const PhTransformf pose(view.pose);
      camera->transform().setPosition(pose.position());
      camera->transform().setRotation(pose.rotation());
      auto lens = std::make_shared<PhCameraComponent3d>();
      lens->setIntrinsics(made.lenses[size_t(view.lens)]);
      camera->addComponent(std::move(lens));
      _node->addChild(std::move(camera));
    }
  }
  if (_node)
    parent->addChild(std::move(_node));
}

void PhPlacePhotoCamerasCommand::undo() {
  PhNode3d *node = _placed.get();
  if (!node || !node->parent())
    return;
  _node = node->parent()->takeChild(node);
}

PH_REGISTRATION {
  PhType<PhPlacePhotoCamerasCommand>("PlacePhotoCamerasCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "CV")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Place Cameras"))
      .constructor<PhObject *, PhObject *>()
      .params({"procedure", "target"});
}
