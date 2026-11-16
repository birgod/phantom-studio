#include "resource/workflow/PhWorkflowResource.hpp"

#include "reflection/PhReflection.hpp"

std::string PhWorkflowResource::getAppliedTo() const { return _appliedTo; }

void PhWorkflowResource::setAppliedTo(const std::string &objectId) {
  if (_appliedTo == objectId)
    return;
  _appliedTo = objectId;
  notifyPropertyChanged("appliedTo");
}

PH_REGISTRATION {
  PhEnum<PhWorkflowState>("WorkflowState")
      .module("Resource")
      .value("NotReady", PhWorkflowState::NotReady)
      .value("Ready", PhWorkflowState::Ready)
      .value("Done", PhWorkflowState::Done);

  PhType<PhWorkflowStep>("WorkflowStep")
      .module("Resource")
      .constructor<>()
      .property("name", &PhWorkflowStep::name)
      .property("title", &PhWorkflowStep::title)
      .property("help", &PhWorkflowStep::help)
      .property("state", &PhWorkflowStep::state)
      .property("targetType", &PhWorkflowStep::targetType)
      .property("commands", &PhWorkflowStep::commands);

  // No constructor: what can be created is a concrete tool.
  PhType<PhWorkflowResource>("WorkflowResource")
      .module("Resource")
      .base_class<PhSensorSourceResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      // A property that reads sensors wants a device or a processor.
      .type_meta(PhMeta::OfferedByName, true)
      .readonly_property("steps", &PhWorkflowResource::getSteps)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The steps in order, each with its state, the commands that apply "
            "its result and the type of object they apply to.")
      .property("appliedTo", &PhWorkflowResource::getAppliedTo,
                &PhWorkflowResource::setAppliedTo)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The id of the scene object the result was last applied to: which "
            "camera this is, for the tools that relate a camera to something "
            "else. Set by the step's commands.");
}
