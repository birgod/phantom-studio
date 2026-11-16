#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhColorLut.hpp"

#include <array>
#include <string>
#include <vector>

// A projector's colour as a camera sees it: what comes off the screen for each
// colour it is sent, and what to send it so that what comes off is what was
// wanted. The camera is the only judge, so everything here is in its units:
// two projectors matched through one camera, with its exposure fixed, look the
// same to that camera.
//
// The model is the one projector compensation uses (Grossberg & Nayar,
// Audet's ProCamCalib): each channel has its own response curve and its own
// colour, and what is left over -- a white segment adding to white, light
// leaking between channels -- is a lattice of measured colours over the
// curves. Nothing here sees a picture; the colours come averaged already.

// One colour sent and what the camera made of it, both 0..1: `shown` as the
// projector was sent it, `seen` as the camera encoded it.
struct PhColorPatch {
  PhColor shown;
  PhColor seen;
};

// The colours to show first, in order: black and white (they find where the
// projector lands), then each channel alone at `rampLevels` steps. What is
// fitted from these alone takes the channels to add.
PH_API std::vector<PhColor> phProjectorColorRamps(int rampLevels);

// Then a lattice of `gridLevels` steps a side, placed by what the ramps found:
// each channel's steps even in its own light, so that how the channels mix is
// measured where it is read back (see forward()). Leaves out what the ramps
// showed already.
class PhProjectorColorModel;
PH_API std::vector<PhColor>
phProjectorColorLattice(const PhProjectorColorModel &ramps, int gridLevels);

class PH_API PhProjectorColorModel {
public:
  // From what was measured, with the camera's own curve undone by
  // `cameraGamma` (1 for a camera that reads light linearly). Invalid, with
  // the reason in `error`, if the patches are not a plan's.
  static PhProjectorColorModel fit(const std::vector<PhColorPatch> &patches,
                                   float cameraGamma,
                                   std::string *error = nullptr);

  bool isValid() const { return _valid; }

  // Light the camera sees for a colour sent, in its linear units.
  std::array<double, 3> forward(const std::array<double, 3> &shown) const;
  // The colour to send for that light: as near as the projector can come.
  std::array<double, 3> inverse(const std::array<double, 3> &seen) const;

  // Sent black: the projector's black and the room's light.
  const std::array<double, 3> &black() const { return _black; }
  // Sent white, less black.
  std::array<double, 3> white() const;
  // Each channel full, less black.
  const std::array<double, 3> &primary(int channel) const {
    return _primary[channel];
  }
  // The power the channel's curve is closest to, to say.
  float channelGamma(int channel) const;
  // How much more white is than its channels together, as a share: 0 for a
  // projector whose channels add, above for one with a white segment.
  float whiteSurplus() const;

  // The share of a channel's full light at a level sent, from its ramp.
  double response(int channel, double level) const;
  double responseInverse(int channel, double share) const;

private:
  bool _valid = false;
  std::array<double, 3> _black{};
  std::array<std::array<double, 3>, 3> _primary{};
  // Each channel's ramp: levels sent and the share of its light, rising.
  std::array<std::vector<double>, 3> _levels;
  std::array<std::vector<double>, 3> _shares;
  std::array<std::vector<double>, 3> _slopes; // for the curve between points
  // The lattice: the levels sent along each axis, the same in light, and the
  // light less black at each node, red fastest.
  std::array<std::vector<double>, 3> _gridLevels;
  std::array<std::vector<double>, 3> _gridAxes;
  std::vector<std::array<double, 3>> _grid;
};

// What a projector is to make of the colours it is sent: `black` for black,
// `white` for white (camera light, black included), and between them its own
// channels' colours along a `gamma` curve -- what a display-encoded picture
// expects of a display.
struct PhProjectorColorTarget {
  std::array<double, 3> black{};
  std::array<double, 3> white{};
  float gamma = 2.2f;
};

// The projector made only consistent: its own black and white, with its grey
// on a clean curve and its channels' curves straightened.
PH_API PhProjectorColorTarget
phOwnColorTarget(const PhProjectorColorModel &model, float gamma);

// Several projectors seen by one camera, made to agree: one white for all of
// them, the brightest that each can make, of the colour of their whites
// together, and if `matchBlack` one black for all of them, the highest any has.
// Empty, with the reason in `error`, if they cannot agree.
PH_API std::vector<PhProjectorColorTarget>
phMatchColorTargets(const std::vector<const PhProjectorColorModel *> &models,
                    bool matchBlack, float gamma, std::string *error = nullptr);

// The light a target asks for a display-encoded colour.
PH_API std::array<double, 3>
phColorTargetAt(const PhProjectorColorModel &model,
                const PhProjectorColorTarget &target, const PhColor &color);

// What to send for each display-encoded colour, so that the projector makes
// what the target asks: the table to put before it (a Color Adjust's LUT).
PH_API PhColorLut phProjectorColorLut(const PhProjectorColorModel &model,
                                      const PhProjectorColorTarget &target,
                                      int size);
