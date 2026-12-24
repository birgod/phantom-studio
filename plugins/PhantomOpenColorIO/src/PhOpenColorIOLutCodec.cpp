#include "PhOpenColorIOLutCodec.hpp"

#include <codec/PhCodecMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <render/PhColorLut.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <memory>

#include <OpenColorIO/OpenColorIO.h>

namespace OCIO = OCIO_NAMESPACE;

namespace {

constexpr int kSampledSize = 65;

// One file in memory, whatever path it is asked for by.
class OneFile : public OCIO::ConfigIOProxy {
public:
  OneFile(const uint8_t *data, size_t size, std::string name)
      : _bytes(data, data + size), _name(std::move(name)) {}

  std::vector<uint8_t> getLutData(const char *) const override {
    return _bytes;
  }
  std::string getConfigData() const override { return {}; }
  std::string getFastLutFileHash(const char *path) const override {
    return std::string_view(path).ends_with(_name) ? _name : std::string();
  }

private:
  std::vector<uint8_t> _bytes;
  std::string _name;
};

// The side of the one 3D table the file is, or the size to work it out at.
int gridOf(const OCIO::ConstProcessorRcPtr &processor) {
  const auto steps = processor->createGroupTransform();
  if (steps->getNumTransforms() != 1)
    return kSampledSize;
  const auto table =
      OCIO_DYNAMIC_POINTER_CAST<OCIO::Lut3DTransform>(steps->getTransform(0));
  if (!table || table->getDirection() != OCIO::TRANSFORM_DIR_FORWARD)
    return kSampledSize;
  const int size = static_cast<int>(table->getGridSize());
  return size >= 2 && size <= PhColorLut::MaxSize ? size : kSampledSize;
}

} // namespace

const std::vector<std::string> &PhOpenColorIOLutCodec::extensions() const {
  // Not `.cc` (a colour correction, but C++ too) and `.vf`, nor the display
  // profiles (`.icc`), which are not made to grade with.
  static const std::vector<std::string> kExtensions = {
      "3dl", "ccc",  "cdl", "clf", "csp", "ctf",   "cub",   "cube",
      "itx", "look", "lut", "m3d", "mga", "spi1d", "spi3d", "spimtx"};
  return kExtensions;
}

bool PhOpenColorIOLutCodec::decode(const uint8_t *data, size_t size,
                                   std::string_view ext, PhColorLut &out,
                                   std::string &error) const {
  try {
    // The library keeps every file it has read by its name, so a name is one
    // content.
    const size_t content = std::hash<std::string_view>{}(
        std::string_view(reinterpret_cast<const char *>(data), size));
    const std::string name = std::format("{:x}-{}.{}", content, size, ext);

    const auto config = OCIO::Config::CreateRaw()->createEditableCopy();
    config->setConfigIOProxy(std::make_shared<OneFile>(data, size, name));
    const auto file = OCIO::FileTransform::Create();
    file->setSrc(name.c_str());
    file->setInterpolation(OCIO::INTERP_BEST);
    const auto processor = config->getProcessor(file);

    PhColorLut lut = PhColorLut::identity(gridOf(processor));
    const int side = lut.size();
    const auto cpu = processor->getDefaultCPUProcessor();
    for (int b = 0; b < side; ++b)
      for (int g = 0; g < side; ++g)
        for (int r = 0; r < side; ++r) {
          float rgb[3] = {lut.inputAt(r), lut.inputAt(g), lut.inputAt(b)};
          cpu->applyRGB(rgb);
          for (float &value : rgb)
            value = std::isfinite(value)
                        ? std::clamp(value, -65504.0f, 65504.0f)
                        : 0.0f;
          lut.setEntry(r, g, b, PhColor(rgb[0], rgb[1], rgb[2], 1.0f));
        }
    out = std::move(lut);
    OCIO::ClearAllCaches();
    return true;
  } catch (const std::exception &e) {
    // It says what each of its formats made of the file, a line each.
    const std::string_view what = e.what();
    error = std::string(what.substr(0, what.find('\n')));
    return false;
  }
}

PH_REGISTRATION {
  PhType<PhOpenColorIOLutCodec>("OpenColorIOLutCodec")
      .module("Codec")
      .constructor<>()
      .base<PhColorLutCodecInterface>()
      .typeMeta(PhMeta::Priority, -10);
}
