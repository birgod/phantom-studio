#include "resource/procedure/PhProcedureResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

std::string PhProcedureResource::appliedTo() const { return _appliedTo; }

void PhProcedureResource::setAppliedTo(const std::string &objectId) {
  if (_appliedTo == objectId)
    return;
  _appliedTo = objectId;
  notifyPropertyChanged("appliedTo");
}

PH_REGISTRATION {
  PhEnum<PhProcedureState>("ProcedureState")
      .module("Resource")
      .value("NotReady", PhProcedureState::NotReady)
      .value("Ready", PhProcedureState::Ready)
      .value("Done", PhProcedureState::Done);

  PhType<PhProcedureStep>("ProcedureStep")
      .module("Resource")
      .constructor<>()
      .property("name", &PhProcedureStep::name)
      .property("title", &PhProcedureStep::title)
      .property("help", &PhProcedureStep::help)
      .property("state", &PhProcedureStep::state)
      .property("targetType", &PhProcedureStep::targetType)
      .property("commands", &PhProcedureStep::commands);

  // No constructor: what can be created is a concrete tool.
  PhType<PhProcedureResource>("ProcedureResource")
      .module("Resource")
      .base_class<PhSensorSourceResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      // A property that reads sensors wants a device or a processor.
      .type_meta(PhMeta::OfferedByName)
      .readonly_property("steps", &PhProcedureResource::steps)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The steps in order, each with its state, the commands that apply "
            "its result and the type of object they apply to.")
      .property("appliedTo", &PhProcedureResource::appliedTo,
                &PhProcedureResource::setAppliedTo)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The id of the scene object the result was last applied to: which "
            "camera this is, for the tools that relate a camera to something "
            "else. Set by the step's commands.");
}
