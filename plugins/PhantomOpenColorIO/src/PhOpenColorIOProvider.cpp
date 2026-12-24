#include "PhOpenColorIOProvider.hpp"

#include <core/PhString.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <sstream>
#include <string_view>
#include <utility>

namespace OCIO = OCIO_NAMESPACE;

namespace {

constexpr const char *kSdrDisplay = "Gamma 2.2 Rec.709 - Display";
constexpr const char *kPqDisplay = "Rec.2100-PQ - Display";
// The engine's light, as the built-in configurations call it.
constexpr const char *kEngineLight = "lin_rec709_scene";

// The tables a configuration names, read as the engine reads files: a path with
// Japanese in it opens on Windows too.
class ProjectFiles : public OCIO::ConfigIOProxy {
public:
  explicit ProjectFiles(std::string config) : _config(std::move(config)) {}

  std::vector<uint8_t> getLutData(const char *path) const override {
    PhFile file(path);
    if (!file.open(PhFile::ReadOnly))
      throw OCIO::Exception((std::string("could not read ") + path).c_str());
    return file.readAllBytes();
  }
  std::string getConfigData() const override { return _config; }
  // Empty says there is no such file, which is how the search paths of a
  // configuration are gone through.
  std::string getFastLutFileHash(const char *path) const override {
    std::error_code error;
    const auto file = PhFilePath::fromUtf8(path);
    const auto size = std::filesystem::file_size(file, error);
    if (error)
      return {};
    const auto written = std::filesystem::last_write_time(file, error);
    return std::format("{}:{}:{}", path, size,
                       written.time_since_epoch().count());
  }

private:
  std::string _config;
};

OCIO::ConstConfigRcPtr readConfig(const std::string &path) {
  const std::filesystem::path file = PhFilePath::resolve(path);
  const std::string extension =
      PhString::toLower(PhFilePath::toUtf8(file.extension()));
  if (extension == ".ocioz")
    return OCIO::Config::CreateFromFile(PhFilePath::toUtf8(file).c_str());

  PhFile source(PhFilePath::toUtf8(file));
  if (!source.open(PhFile::ReadOnly))
    throw OCIO::Exception("the file could not be opened");
  const auto bytes = source.readAllBytes();
  const std::string text(bytes.begin(), bytes.end());
  std::istringstream stream(text);
  const auto config =
      OCIO::Config::CreateFromStream(stream)->createEditableCopy();
  config->setWorkingDir(PhFilePath::toUtf8(file.parent_path()).c_str());
  config->setConfigIOProxy(std::make_shared<ProjectFiles>(text));
  return config;
}

// Never the configuration in use: what its colours are told by.
const OCIO::ConstConfigRcPtr &reference() {
  static const OCIO::ConstConfigRcPtr config =
      OCIO::Config::CreateFromBuiltinConfig(
          PhOpenColorIOProvider::kDefaultConfig);
  return config;
}

bool hasDisplay(const OCIO::ConstConfigRcPtr &config, std::string_view name) {
  for (int i = 0; i < config->getNumDisplays(); ++i)
    if (name == config->getDisplay(i))
      return true;
  return false;
}

bool hasView(const OCIO::ConstConfigRcPtr &config, const std::string &display,
             std::string_view name) {
  for (int i = 0; i < config->getNumViews(display.c_str()); ++i)
    if (name == config->getView(display.c_str(), i))
      return true;
  return false;
}

// What a view's numbers are, by its colour space; null for a view that is a
// named transform.
OCIO::ConstColorSpaceRcPtr signalOf(const OCIO::ConstConfigRcPtr &config,
                                    const std::string &display,
                                    const std::string &view) {
  return config->getColorSpace(config->getResolvedDisplayViewColorSpaceName(
      display.c_str(), view.c_str()));
}

bool isHdr(const OCIO::ConstColorSpaceRcPtr &signal) {
  return signal && std::string_view(signal->getEncoding()) == "hdr-video";
}

std::string automaticDisplay(const OCIO::ConstConfigRcPtr &config, bool hdr) {
  // The engine's own signals first, where the configuration has them.
  if (const char *own = hdr ? kPqDisplay : kSdrDisplay; hasDisplay(config, own))
    return own;
  const std::string first = config->getDefaultDisplay();
  std::vector<std::string> names = {first};
  for (int i = 0; i < config->getNumDisplays(); ++i)
    names.emplace_back(config->getDisplay(i));
  for (const auto &name : names)
    if (isHdr(signalOf(config, name, config->getDefaultView(name.c_str()))) ==
        hdr)
      return name;
  return first;
}

// Where the engine's light and a configuration meet: a colour space of the
// configuration's, and the one of reference() that is the same.
struct MeetingPlace {
  std::string theirs;
  std::string ours; // empty when `theirs` is the light itself

  // Null when there is nothing to do.
  OCIO::ConstProcessorRcPtr fromLight() const {
    return ours.empty() ? nullptr
                        : reference()->getProcessor(kEngineLight, ours.c_str());
  }
  OCIO::ConstProcessorRcPtr toLight() const {
    return ours.empty() ? nullptr
                        : reference()->getProcessor(ours.c_str(), kEngineLight);
  }
};

MeetingPlace meetingPlace(const OCIO::ConstConfigRcPtr &config) {
  // As the built-in configurations and the ACES 1 ones call it.
  for (const char *name : {kEngineLight, "Linear Rec.709 (sRGB)", "lin_srgb",
                           "Utility - Linear - sRGB"})
    if (const auto space = config->getColorSpace(name))
      return {space->getName(), {}};
  const char *theirs = nullptr;
  const char *ours = nullptr;
  OCIO::Config::IdentifyInterchangeSpace(
      &theirs, &ours, config,
      config->hasRole(OCIO::ROLE_SCENE_LINEAR)
          ? OCIO::ROLE_SCENE_LINEAR
          : config->getColorSpaceNameByIndex(0),
      reference(), kEngineLight);
  return {theirs, ours};
}

void runOver(const OCIO::ConstProcessorRcPtr &processor,
             std::vector<float> &triples) {
  if (!processor || processor->isNoOp())
    return;
  OCIO::PackedImageDesc pixels(triples.data(),
                               static_cast<long>(triples.size() / 3), 1, 3);
  processor->getDefaultCPUProcessor()->apply(pixels);
}

} // namespace

PhOpenColorIOProvider::PhOpenColorIOProvider()
    // Not from zero: the plugin unloaded and loaded again would count the same
    // numbers for other configurations.
    : _revision(static_cast<uint64_t>(
          std::chrono::steady_clock::now().time_since_epoch().count())) {}

const std::shared_ptr<PhOpenColorIOProvider> &PhOpenColorIOProvider::shared() {
  static const auto provider = std::make_shared<PhOpenColorIOProvider>();
  return provider;
}

std::vector<std::string> PhOpenColorIOProvider::builtinConfigs() {
  const auto &registry = OCIO::BuiltinConfigRegistry::Get();
  std::vector<std::string> names;
  // The newest last there, and wanted first.
  for (size_t i = registry.getNumBuiltinConfigs(); i-- > 0;)
    names.emplace_back(registry.getBuiltinConfigName(i));
  return names;
}

void PhOpenColorIOProvider::setConfiguration(const std::string &builtin,
                                             const std::string &file) {
  const std::lock_guard lock(_mutex);
  if (_builtin == builtin && _file == file)
    return;
  _builtin = builtin;
  _file = file;
  _config.reset();
  _error.clear();
  ++_revision;
}

OCIO::ConstConfigRcPtr PhOpenColorIOProvider::config(std::string &error) const {
  const std::lock_guard lock(_mutex);
  if (!_config && _error.empty()) {
    const std::string &named = _builtin.empty() ? kDefaultConfig : _builtin;
    try {
      _config = _file.empty()
                    ? OCIO::Config::CreateFromBuiltinConfig(named.c_str())
                    : readConfig(_file);
    } catch (const std::exception &e) {
      _error = std::format("The colour configuration {} could not be read: {}",
                           _file.empty() ? named : _file, e.what());
    }
  }
  error = _error;
  return _config;
}

std::vector<std::string> PhOpenColorIOProvider::displays() const {
  std::vector<std::string> names;
  std::string error;
  if (const auto from = config(error))
    for (int i = 0; i < from->getNumDisplays(); ++i)
      names.emplace_back(from->getDisplay(i));
  return names;
}

std::vector<std::string>
PhOpenColorIOProvider::views(const std::string &display, bool hdr) const {
  std::vector<std::string> names;
  std::string error;
  if (const auto from = config(error)) {
    const std::string on =
        display.empty() ? automaticDisplay(from, hdr) : display;
    for (int i = 0; i < from->getNumViews(on.c_str()); ++i)
      names.emplace_back(from->getView(on.c_str(), i));
  }
  return names;
}

std::vector<std::string> PhOpenColorIOProvider::looks() const {
  std::vector<std::string> names;
  std::string error;
  if (const auto from = config(error))
    for (int i = 0; i < from->getNumLooks(); ++i)
      names.emplace_back(from->getLookNameByIndex(i));
  return names;
}

bool PhOpenColorIOProvider::bakeView(const PhViewTransformRequest &request,
                                     PhBakedViewTransform &out,
                                     std::string &error) {
  const auto from = config(error);
  if (!from)
    return false;
  try {
    const std::string display = request.display.empty()
                                    ? automaticDisplay(from, request.hdr)
                                    : request.display;
    if (!hasDisplay(from, display)) {
      error =
          std::format("The colour configuration has no display {}.", display);
      return false;
    }
    const std::string view = request.view.empty()
                                 ? from->getDefaultView(display.c_str())
                                 : request.view;
    if (!hasView(from, display, view)) {
      error = std::format("{} has no view {}.", display, view);
      return false;
    }

    const MeetingPlace meeting = meetingPlace(from);
    const std::string &light = meeting.theirs;
    const auto show = OCIO::DisplayViewTransform::Create();
    show->setSrc(light.c_str());
    show->setDisplay(display.c_str());
    show->setView(view.c_str());
    const auto steps = OCIO::GroupTransform::Create();
    if (!request.look.empty()) {
      // The look asked for, in place of what the view would apply.
      const auto look = OCIO::LookTransform::Create();
      look->setSrc(light.c_str());
      look->setDst(light.c_str());
      look->setLooks(request.look.c_str());
      steps->appendTransform(look);
      show->setLooksBypass(true);
    }
    steps->appendTransform(show);

    const auto signal = signalOf(from, display, view);
    OCIO::ConstProcessorRcPtr leave;
    if (isHdr(signal)) {
      out.output = {PhColorPrimaries::BT2020, PhColorTransfer::Pq};
      if (std::string_view(signal->getName()) != kPqDisplay)
        leave = OCIO::Config::GetProcessorFromConfigs(from, signal->getName(),
                                                      reference(), kPqDisplay);
    } else {
      out.output = {};
    }

    PhColorLut lut = PhColorLut::identity(request.size);
    lut.setInput(PhColorLutInput::Pq);
    const int size = lut.size();
    std::vector<float> triples;
    triples.reserve(static_cast<size_t>(size) * size * size * 3);
    for (int b = 0; b < size; ++b)
      for (int g = 0; g < size; ++g)
        for (int r = 0; r < size; ++r)
          for (const int at : {r, g, b})
            triples.push_back(lut.inputAt(at));
    runOver(meeting.fromLight(), triples);
    runOver(from->getProcessor(steps), triples);
    runOver(leave, triples);

    // As far as the half floats of a texture go; a view that divides by nothing
    // leaves no hole in the picture.
    const auto held = [](float value) {
      return std::isfinite(value) ? std::clamp(value, -65504.0f, 65504.0f)
                                  : 0.0f;
    };
    size_t at = 0;
    for (int b = 0; b < size; ++b)
      for (int g = 0; g < size; ++g)
        for (int r = 0; r < size; ++r, at += 3)
          lut.setEntry(r, g, b,
                       PhColor(held(triples[at]), held(triples[at + 1]),
                               held(triples[at + 2]), 1.0f));
    lut.setTitle(view);
    out.lut = std::move(lut);
    out.display = display;
    out.view = view;
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

std::vector<std::string> PhOpenColorIOProvider::colorSpaces() const {
  std::vector<std::string> all;
  std::vector<std::string> ofFiles;
  std::string error;
  if (const auto from = config(error))
    for (int i = 0; i < from->getNumColorSpaces(); ++i) {
      const auto space = from->getColorSpace(from->getColorSpaceNameByIndex(i));
      if (!space || space->isData())
        continue;
      all.emplace_back(space->getName());
      if (space->hasCategory("file-io"))
        ofFiles.emplace_back(space->getName());
    }
  // A configuration that says which of them files come in is taken at its word.
  return ofFiles.empty() ? all : ofFiles;
}

PhColorConversion PhOpenColorIOProvider::toLight(const std::string &colorSpace,
                                                 std::string &error) {
  const auto from = config(error);
  if (!from)
    return {};
  try {
    if (!from->getColorSpace(colorSpace.c_str())) {
      error = std::format("The colour configuration has no colour space {}.",
                          colorSpace);
      return {};
    }
    const MeetingPlace meeting = meetingPlace(from);
    std::vector<OCIO::ConstCPUProcessorRcPtr> steps;
    for (const auto &step :
         {from->getProcessor(colorSpace.c_str(), meeting.theirs.c_str()),
          meeting.toLight()})
      if (step && !step->isNoOp())
        steps.push_back(step->getDefaultCPUProcessor());
    return [steps = std::move(steps)](float *rgba, size_t pixels) {
      if (pixels == 0)
        return;
      OCIO::PackedImageDesc image(rgba, static_cast<long>(pixels), 1, 4);
      for (const auto &step : steps)
        step->apply(image);
    };
  } catch (const std::exception &e) {
    error = e.what();
    return {};
  }
}
