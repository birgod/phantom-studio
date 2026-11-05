#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>

class PhMediaSource;

/**
 * @brief An asset that opens to a media source
 *
 * The four inputs -- a movie file, a camera, a stream, a card -- are referenced
 * the way this engine references everything: as a resource, through
 * PhResourceClaim, the property panel's picker and asset serialization. This is
 * what they have in common as *assets*; PhMediaSource is what they have in
 * common as *producers*, and openSource() is the one step between.
 *
 * **Who gets which source is the whole design.** A live input hands back the
 * one capture it owns, because every consumer wants the same "now" and a second
 * connection to the same camera or stream would be a second connection to the
 * same camera or stream. A positioned asset builds one per caller instead: two
 * textures may legitimately sit at different times in the same movie. That is
 * the same split PhMediaSource::transport() draws, seen from the asset side.
 */
class PH_API PhMediaResource : public PhResource {
public:
  // A source to read frames from. Null when nothing is open yet, which is a
  // normal state: a live input has no capture until the resource is enabled.
  //
  // Cheap for live inputs (a shared_ptr copy of what is already running) and
  // not cheap for a movie (it builds a playhead), so a consumer keeps what it
  // gets rather than asking per frame -- except for live inputs, where asking
  // again is how a swapped device is noticed.
  virtual std::shared_ptr<PhMediaSource> openSource() = 0;

  // Whether what this opens has a position -- a playhead to seek, loop and
  // report a duration for. The asset-side half of PhMediaSource::transport(),
  // and the reason it is asked here as well: transport() only answers once a
  // source is open, while an editor sitting on a stopped scene has to decide
  // what a transport means for this asset before anything is opened.
  virtual bool isPositioned() const = 0;
};
