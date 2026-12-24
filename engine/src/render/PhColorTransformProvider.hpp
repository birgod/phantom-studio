#pragma once

#include "core/PhImage.hpp"
#include "core/PhProvider.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhColorLut.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Which of a colour configuration's ways of showing a scene is wanted. An empty
// name is the configuration's own choice.
struct PhViewTransformRequest {
  // The display the picture is graded for ("Rec.1886 Rec.709 - Display").
  // Empty: one that shows an SDR picture, or an HDR one, as `hdr` says.
  std::string display;
  // One of the display's views ("ACES 2.0 - SDR 100 nits (Rec.709)").
  std::string view;
  // A look applied before it, or several, in the configuration's own notation.
  std::string look;
  bool hdr = false;
  // Entries along each side of the table. By PQ code 65 leave an ACES output
  // transform a fraction of an 8-bit step off.
  int size = 65;

  bool operator==(const PhViewTransformRequest &) const = default;
};

// A view transform as a table: PhViewTransformSettings, before it has a
// texture.
struct PhBakedViewTransform {
  // Over the scene's light (PhColorLutInput::Pq, BT.709, 1.0 the white of a
  // surface fully lit), its entries a signal in `output`.
  PhColorLut lut;
  PhColorSpace output;
  // What the empty names of the request came to.
  std::string display;
  std::string view;
};

// Colour management by a configuration of displays and the views on them
// (OpenColorIO's, with PhantomOpenColorIO). A provider bakes; how a baked view
// is drawn with is the engine's (PhPostProcessChain) and knows no library.
//
// Called from any thread, several at once.
class PH_API PhColorTransformProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "color";

  // Another number whenever what the names mean may have changed: another
  // configuration was chosen. Asked every frame.
  virtual uint64_t revision() const = 0;

  virtual std::vector<std::string> displays() const = 0;
  // Of a display, or with an empty name of the one a request means by it.
  virtual std::vector<std::string> views(const std::string &display,
                                         bool hdr) const = 0;
  virtual std::vector<std::string> looks() const = 0;

  // Takes a tenth of a second or more. False with the reason in `error`.
  virtual bool bakeView(const PhViewTransformRequest &request,
                        PhBakedViewTransform &out, std::string &error) = 0;
};
