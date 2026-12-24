#include "resource/device/PhVideoInputResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "media/PhVideoReadingSettings.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPictureColorSpace.hpp"

struct PhVideoInputResource::Impl {
  PhVideoReadingSettings look{
      {"As the signal says.", "The picture is as its signal says."}};
};

PhVideoInputResource::PhVideoInputResource()
    : _impl(std::make_unique<Impl>()) {}

PhVideoInputResource::~PhVideoInputResource() = default;

void PhVideoInputResource::setColorSpace(const std::string &name) {
  if (_impl->look.setColorSpace(name))
    notifyPropertyChanged("colorSpace");
}

std::string PhVideoInputResource::colorSpace() const {
  return _impl->look.colorSpace();
}

bool PhVideoInputResource::hasColorSpace() const {
  return !colorSpace().empty();
}

std::string PhVideoInputResource::colorSpaceOptions() const {
  return phColorSpaceOptions("As the signal says");
}

void PhVideoInputResource::setLevels(PhVideoLevels to) {
  if (_impl->look.setLevels(to))
    notifyPropertyChanged("levels");
}

PhVideoLevels PhVideoInputResource::levels() const {
  return _impl->look.levels();
}

PhDiagnostic PhVideoInputResource::colorStatus() const {
  return _impl->look.status();
}

const PhVideoReading &PhVideoInputResource::reading() const {
  return *_impl->look.reading();
}

void PhVideoInputResource::readColorSpace() {
  if (_impl->look.read())
    notifyPropertyChanged("colorStatus");
}

// Whoever shows it holds it in use, which loads it first: the first picture is
// read right.
void PhVideoInputResource::onLoad() { readColorSpace(); }

void PhVideoInputResource::onEdited() { readColorSpace(); }

PH_REGISTRATION {
  PhType<PhVideoInputResource>("VideoInputResource")
      .module("Resource")
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .property("colorSpace", &PhVideoInputResource::colorSpace,
                &PhVideoInputResource::setColorSpace)
      .meta(PhMeta::OptionsMethod, "colorSpaceOptions")
      .meta(PhMeta::NamesFromProvider, "color")
      .meta(PhMeta::Description,
            "What the numbers in the pictures are in, such as a camera's log "
            "(ARRI LogC, S-Log3, V-Log): they are turned into the light they "
            "stand for wherever the picture is shown. What reads the device's "
            "sensor gets it as it came. Empty is what the signal says of "
            "itself. Needs a plugin that manages colour (OpenColorIO).")
      .method("colorSpaceOptions", &PhVideoInputResource::colorSpaceOptions)
      .meta(PhMeta::ReadOnly)
      .readOnlyProperty("hasColorSpace", &PhVideoInputResource::hasColorSpace)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("colorStatus", &PhVideoInputResource::colorStatus)
      .meta(PhMeta::EditorVisibleWhen, "hasColorSpace")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether the colour space could be used.")
      .property("levels", &PhVideoInputResource::levels,
                &PhVideoInputResource::setLevels)
      .meta(PhMeta::Description,
            "Which codes the pictures use: Video has black on 16 and white on "
            "235 of 255, Full uses all of them. Auto is what the signal says, "
            "which is often wrong for a camera's log: S-Log3 is Full. Too "
            "much contrast, or blacks that are lost, mean Full. A picture that "
            "arrives as RGB is changed only along with a colour space.");
}
