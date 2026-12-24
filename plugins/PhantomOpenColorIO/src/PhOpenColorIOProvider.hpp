#pragma once

#include <render/PhColorTransformProvider.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <OpenColorIO/OpenColorIO.h>

// The displays and views of an OpenColorIO configuration, baked into tables,
// and its colour spaces, which pictures are converted from exactly.
//
// The table's signal is what the configuration makes for an SDR display, as it
// is: whoever picks "sRGB - Display" has one plugged in, and the engine sends
// an 8-bit picture out untouched. For an HDR display it is converted to PQ on
// BT.2020, whichever HDR signal the display takes, because the engine makes
// that signal from light itself.
class PhOpenColorIOProvider : public PhColorTransformProvider {
public:
  // By its full name and not "studio-config-latest": a new version of the
  // library must not change the look of a finished show.
  static constexpr const char *kDefaultConfig =
      "studio-config-v5.0.0_aces-v2.1_ocio-v2.6";

  PhOpenColorIOProvider();

  // The plugin's one, which its settings and the engine share.
  static const std::shared_ptr<PhOpenColorIOProvider> &shared();
  static std::vector<std::string> builtinConfigs();

  // The configuration in `file` (.ocio, .ocioz; project:// paths work), or with
  // no file the built-in one of this name, or the default one. Read when it is
  // first asked for.
  void setConfiguration(const std::string &builtin, const std::string &file);

  std::string name() const override { return "OpenColorIO"; }
  uint64_t revision() const override { return _revision; }
  std::vector<std::string> displays() const override;
  std::vector<std::string> views(const std::string &display,
                                 bool hdr) const override;
  std::vector<std::string> looks() const override;
  bool bakeView(const PhViewTransformRequest &request,
                PhBakedViewTransform &out, std::string &error) override;
  std::vector<std::string> colorSpaces() const override;
  PhColorConversion toLight(const std::string &colorSpace,
                            std::string &error) override;

private:
  // Null with the reason when it cannot be read.
  OCIO_NAMESPACE::ConstConfigRcPtr config(std::string &error) const;

  std::atomic<uint64_t> _revision;
  mutable std::mutex _mutex; // the rest
  std::string _builtin;
  std::string _file;
  mutable OCIO_NAMESPACE::ConstConfigRcPtr _config;
  mutable std::string _error; // why there is none, until another is chosen
};
