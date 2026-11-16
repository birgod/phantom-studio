#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>

class PhMediaSource;

/**
 * @brief A media file as an asset: something with a playhead
 *
 * A movie is referenced the way this engine references everything: as a
 * resource, through PhResourceClaim, the property panel's picker and asset
 * serialization. openSource() builds a playhead for each caller: two textures
 * may legitimately sit at different times in the same movie.
 *
 * Live inputs (a stream, a capture card, a webcam) are devices
 * (PhDeviceResource) instead, opened and shared through the device's
 * PhMediaService: every consumer wants the same "now", and a second connection
 * to the same stream would be a second connection. PhMediaPlayback takes
 * either.
 */
class PH_API PhMediaResource : public PhResource {
public:
  // A playhead of its own. Not cheap (it opens the file), so a consumer keeps
  // what it gets rather than asking per frame.
  virtual std::shared_ptr<PhMediaSource> openSource() = 0;
};
