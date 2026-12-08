#pragma once

#include "reflection/PhApi.hpp"
#include <video/PhVideoFrame.hpp>

#include <cstdint>
#include <string>

class PhTransport;

/**
 * @brief Something that produces media: a file, a camera, a stream, a card
 *
 * The four differ in where the pictures come from and in nothing else that a
 * consumer cares about, so a texture, a graph node or an audio bus works
 * against this and never learns which one it has.
 *
 * **Live or positioned is answered by transport(), not by a flag.** A movie has
 * a playhead, so it hands out the frame at that position and two consumers may
 * legitimately want different ones -- which is why a movie source is owned per
 * consumer. A camera has no playhead: there is only "now", so every consumer
 * wants the same frame and the capture is shared by identity. That difference
 * is not a detail of four implementations; it decides how each is shared, and
 * it is visible here as whether there is a transport to ask.
 *
 * **Threading contract.** A source produces on its own thread (or a device's
 * callback). acquireFrame() must not wait on I/O, must not open or discover
 * anything, and is called from the render path -- so a source that is not ready
 * says so rather than blocking until it is. Conversions (YUV to RGB, planar to
 * interleaved) belong on the producing side, never on the thread that asks.
 */
class PH_API PhMediaSource {
public:
  virtual ~PhMediaSource() = default;

  virtual bool open() = 0;
  virtual void close() = 0;
  virtual bool isOpen() const = 0;

  // Rises once per published frame. Consumers compare it instead of comparing
  // pixels or pointers: it is an integer, and it stays right when a pool hands
  // the same buffer back.
  //
  // **Acquire first, then compare.** For a positioned source the count is
  // produced *by* acquiring -- taking the frame is what advances the playhead
  // -- so gating the acquire on the count is circular: nothing advances, and
  // playback stops on whatever frame was showing. A live source is indifferent
  // to the order, so this is the order everything uses.
  virtual uint64_t frameCount() const = 0;

  // The frame to show now. Invalid before the first one arrives, which is a
  // normal state and not an error -- a stream that has not connected yet and a
  // file that has not decoded yet look the same from here.
  //
  // Not const: for a positioned source this advances the playhead's frame to
  // the one the clock has reached, so asking is not a pure query. A live source
  // simply hands back what it last published.
  virtual PhVideoFrame acquireFrame() = 0;

  // Hand frames over in the form the GPU takes them: the blocks a GPU-ready
  // codec stored (HAP), the decoder's NV12, a capture card's UYVY or v210. A
  // consumer that uploads to a texture asks for this; one that reads pixels
  // leaves it off and keeps the RGBA8 guarantee (an HDR signal toned down to
  // SDR). A source with nothing else to hand over ignores the request, which is
  // the default.
  virtual void setAcceptCompressedVideo(bool accept) { (void)accept; }

  // Which mix this source's own sound goes to, by name (empty = master). For
  // sources that put their sound in the mixer themselves; one that hands its
  // audio to the caller (readAudio) has nothing to route and ignores it.
  virtual void setAudioBus(const std::string &bus) { (void)bus; }

  // Interleaved float audio produced since the last call, at `channels`.
  // Returns the frames written; a source with no audio writes none.
  virtual int readAudio(float *out, int frames, int channels) {
    (void)out;
    (void)frames;
    (void)channels;
    return 0;
  }

  // The playhead, when this source has one. Null means live: there is only
  // now, so there is nothing to position, and the source is shared rather than
  // owned per consumer.
  virtual PhTransport *transport() { return nullptr; }
  const PhTransport *transport() const {
    return const_cast<PhMediaSource *>(this)->transport();
  }

  // Shorthand for the question everything downstream actually asks.
  bool isLive() const { return transport() == nullptr; }
};
