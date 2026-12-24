#include "resource/output/PhOutputResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "network/PhShowGroupServer.hpp"
#include "network/PhShowGroupSettings.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <mutex>
#include <set>

struct PhOutputResource::Impl {
  std::string audioBus;
  std::string machine;      // under the mutex
  mutable std::mutex mutex; // the device, read by the output thread
  PhRef<PhSensorSourceResource> timecode;
  PhOutputColor outputColor = PhOutputColor::Sdr;
  PhHdrMetadata hdrMetadata;
};

PhOutputResource::PhOutputResource() : _impl(std::make_unique<Impl>()) {}
PhOutputResource::~PhOutputResource() = default;

std::string PhOutputResource::machine() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->machine;
}

void PhOutputResource::setMachine(const std::string &machine) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->machine == machine)
      return;
    _impl->machine = machine;
  }
  notifyPropertyChanged("machine");
}

std::string PhOutputResource::machineOptions() const {
  std::set<std::string> names{phShowMachineName(), machine()};
  if (const auto *show =
          PhEngine::instance().findSubsystem<PhShowGroupServer>())
    for (const PhShowMachine &one : show->machines())
      names.insert(one.name);
  std::string options;
  for (const std::string &name : names)
    if (!name.empty())
      options += (options.empty() ? "" : "\n") + name;
  return options;
}

void PhOutputResource::setAudioBus(const std::string &bus) {
  if (_impl->audioBus == bus)
    return;
  _impl->audioBus = bus;
  invalidateTarget();
}

const std::string &PhOutputResource::audioBus() const {
  return _impl->audioBus;
}

void PhOutputResource::invalidateTarget() { incrementVersion(); }

PhRef<PhSensorSourceResource> PhOutputResource::timecode() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->timecode;
}

void PhOutputResource::setTimecode(PhRef<PhSensorSourceResource> device) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->timecode.get() == device.get())
      return;
    _impl->timecode = device;
  }
  notifyPropertyChanged("timecode");
}

std::shared_ptr<PhTimecodeSensor> PhOutputResource::timecodeSource() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->timecode.get();
  return device ? device->find<PhTimecodeSensor>() : nullptr;
}

PhOutputColor PhOutputResource::outputColor() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->outputColor;
}

void PhOutputResource::setOutputColor(PhOutputColor color) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->outputColor == color)
      return;
    _impl->outputColor = color;
  }
  // The surface, the signal's format and its metadata are all chosen at open.
  invalidateTarget();
  notifyPropertyChanged("outputColor");
}

bool PhOutputResource::outputIsHdr() const {
  return outputColor() != PhOutputColor::Sdr;
}

PhHdrMetadata PhOutputResource::hdrMetadata() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->hdrMetadata;
}

void PhOutputResource::setHdrMetadata(const PhHdrMetadata &metadata) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->hdrMetadata == metadata)
      return;
    _impl->hdrMetadata = metadata;
  }
  // Cards take it at open: AJA's HDMI InfoFrame is set once, DeckLink's frames
  // are stamped when they are made.
  invalidateTarget();
}

#define PH_HDR_METADATA_FIELD(Name, field, Type)                               \
  Type PhOutputResource::hdr##Name() const { return hdrMetadata().field; }     \
  void PhOutputResource::setHdr##Name(Type value) {                            \
    auto metadata = hdrMetadata();                                             \
    if (metadata.field == value)                                               \
      return;                                                                  \
    metadata.field = value;                                                    \
    setHdrMetadata(metadata);                                                  \
    notifyPropertyChanged("hdr" #Name);                                        \
  }

PH_HDR_METADATA_FIELD(MasteringDisplay, masteringDisplay, PhHdrMasteringDisplay)
PH_HDR_METADATA_FIELD(MaxMasteringLuminance, maxMasteringLuminance, float)
PH_HDR_METADATA_FIELD(MinMasteringLuminance, minMasteringLuminance, float)
PH_HDR_METADATA_FIELD(MaxContentLightLevel, maxContentLightLevel, float)
PH_HDR_METADATA_FIELD(MaxFrameAverageLightLevel, maxFrameAverageLightLevel,
                      float)

#undef PH_HDR_METADATA_FIELD

PH_REGISTRATION {
  PhEnum<PhOutputColor>("OutputColor")
      .module("Resource")
      .value("SDR", PhOutputColor::Sdr)
      .value("PQ", PhOutputColor::Pq)
      .value("HLG", PhOutputColor::Hlg);

  PhEnum<PhHdrMasteringDisplay>("HdrMasteringDisplay")
      .module("Resource")
      .value("BT2020", PhHdrMasteringDisplay::Bt2020)
      .value("P3D65", PhHdrMasteringDisplay::P3D65);

  PhType<PhOutputResource>("OutputResource")
      .module("Resource")
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Output")
      .typeMeta(PhMeta::AssetIcon, "device-tv")
      .typeMeta(PhMeta::AssetColor, "#c586c0")
      .property("machine", &PhOutputResource::machine,
                &PhOutputResource::setMachine)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "machineOptions")
      .meta(PhMeta::Description,
            "Where several machines play the show: the one this device is on, "
            "as that is called in its settings (Show Group > Machine). Empty: "
            "all of them.")
      .method("machineOptions", &PhOutputResource::machineOptions)
      .property("audioBus", &PhOutputResource::audioBus,
                &PhOutputResource::setAudioBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "Which mix this device carries. Empty means the master mix.")
      .property("timecode", &PhOutputResource::timecode,
                &PhOutputResource::setTimecode)
      .meta(PhMeta::Description,
            "A timecode device (an LTC Reader, Art-Net Timecode) whose code "
            "each frame carries, where the signal keeps one: NDI's timecode, "
            "RP 188 on SDI. Empty: none.")
      .property("outputColor", &PhOutputResource::outputColor,
                &PhOutputResource::setOutputColor)
      .meta(PhMeta::Description,
            "What the signal carries: SDR, or HDR as PQ (HDR10) or HLG on "
            "BT.2020. Scenes of either kind are converted to it; an SDR "
            "picture's white becomes HDR's reference white (203 nits). An "
            "output window needs the display in HDR mode, an AJA or DeckLink "
            "output sends 10-bit YCbCr with the signal's metadata. Other "
            "devices send SDR.")
      .readOnlyProperty("outputIsHdr", &PhOutputResource::outputIsHdr)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("hdrMasteringDisplay", &PhOutputResource::hdrMasteringDisplay,
                &PhOutputResource::setHdrMasteringDisplay)
      .meta(PhMeta::EditorVisibleWhen, "outputIsHdr")
      .meta(PhMeta::Description,
            "The primaries of the monitor the show was graded on, as the HDR "
            "metadata declares them (SMPTE ST 2086). Most HDR is graded on a "
            "P3 monitor; the signal is BT.2020 either way.")
      .property("hdrMaxMasteringLuminance",
                &PhOutputResource::hdrMaxMasteringLuminance,
                &PhOutputResource::setHdrMaxMasteringLuminance)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 10000.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Unit, "cd/m2")
      .meta(PhMeta::EditorVisibleWhen, "outputIsHdr")
      .meta(PhMeta::Description,
            "The grading monitor's peak luminance. A PQ display tone-maps "
            "what is brighter than itself by it.")
      .property("hdrMinMasteringLuminance",
                &PhOutputResource::hdrMinMasteringLuminance,
                &PhOutputResource::setHdrMinMasteringLuminance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.0001)
      .meta(PhMeta::Decimals, 4)
      .meta(PhMeta::Unit, "cd/m2")
      .meta(PhMeta::EditorVisibleWhen, "outputIsHdr")
      .meta(PhMeta::Description, "The grading monitor's black level.")
      .property("hdrMaxContentLightLevel",
                &PhOutputResource::hdrMaxContentLightLevel,
                &PhOutputResource::setHdrMaxContentLightLevel)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 10000.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Unit, "cd/m2")
      .meta(PhMeta::EditorVisibleWhen, "outputIsHdr")
      .meta(PhMeta::Description,
            "MaxCLL: the brightest pixel the show contains. 0 means not "
            "known, which is what a live show usually has to say.")
      .property("hdrMaxFrameAverageLightLevel",
                &PhOutputResource::hdrMaxFrameAverageLightLevel,
                &PhOutputResource::setHdrMaxFrameAverageLightLevel)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 10000.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Unit, "cd/m2")
      .meta(PhMeta::EditorVisibleWhen, "outputIsHdr")
      .meta(PhMeta::Description,
            "MaxFALL: the brightest frame average the show contains. 0 means "
            "not known.")
      // Reflected so anything can ask a device kind what it is without knowing
      // the class: the settings page shows a screen picker for one and a
      // device-name field for the other, and reflection is how it tells them
      // apart without a list of type names to keep in step.
      .readOnlyProperty("occupiesDisplay", &PhOutputResource::occupiesDisplay)
      .meta(PhMeta::Description, "Whether this device takes over a screen.")
      .meta(PhMeta::EditorVisible, false);
}
