#pragma once

#include "reflection/PhApi.hpp"

class PhTransport;

/**
 * @brief A component that exposes a playback transport
 *
 * The seam a timeline uses to conduct media: a Media / Audio track clip names a
 * scene object by id, and the timeline drives the transport that object's
 * component provides (Unity Timeline / UE Sequencer style — the timeline is the
 * conductor, the placed component owns the resource and its display). Any
 * component that owns a PhTransport (media / audio player) implements this so
 * getComponent<PhTransportProvider>() resolves it uniformly across 2D / 3D.
 */
class PH_API PhTransportProvider {
public:
  virtual ~PhTransportProvider() = default;

  // The playback core to drive (nullptr when none). Owned by the component.
  virtual PhTransport *transport() = 0;
};
