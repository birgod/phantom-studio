#pragma once

#include "core/PhImage.hpp"
#include "core/PhProvider.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhColorLut.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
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

// Turns pixels, four 32-bit floats each, into the engine's light where they
// are: linear on BT.709 primaries, 1.0 the white of a surface fully lit. What
// becomes of the fourth is not said. Several threads may call one at once, each
// with pixels of its own. It is the provider's code: let go of it before the
// lease it was asked for under.
using PhColorConversion = std::function<void(float *rgba, size_t pixels)>;

// Colour management by a configuration of displays, the views on them, and the
// colour spaces pictures come in (OpenColorIO's, with PhantomOpenColorIO). A
// provider bakes a view and converts pixels; how a baked view is drawn with
// (PhPostProcessChain) and a picture read (phReadPicture) is the engine's, and
// knows no library.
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

  // What a picture's numbers may be in: "ACEScg", "ARRI LogC4". A name that is
  // not among them may still be known.
  virtual std::vector<std::string> colorSpaces() const = 0;
  // From one of them to the engine's light. Null with the reason in `error`.
  virtual PhColorConversion toLight(const std::string &colorSpace,
                                    std::string &error) = 0;
};
