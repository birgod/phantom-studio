#pragma once

#include "core/PhPlayPace.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhImage;
class PhMediaSource;
class PhResource;
class PhTransport;
class PhVideoFrame;

/**
 * @brief A media input, held open and read: the part every consumer repeats
 *
 * The input is a media asset (a movie, a stream, a card) or a device with a
 * picture (a webcam, a depth camera): either is a "source" to whoever shows
 * it, and only this tells them apart. A device is read through one of its
 * sensors (PhSensorPictureSource), chosen by name.
 *
 * A media texture, a 2D player component and a 3D player component all do the
 * same four things with a media input — hold the asset reference, open a source
 * from it, keep the authored transport, and take the frames it produces. None
 * of the four is difficult, but each has a rule that is wrong in a way nothing
 * catches (see below), and writing them three times is how two of the copies
 * drift.
 *
 * Not a resource and not a component: this is the shared middle, owned by
 * whoever shows the frames.
 *
 * **What the owner still decides**: what to do with a frame. A texture uploads
 * it, a component pushes it into one — and either can fail, which is why the
 * record of "what has actually been shown" stays with the owner.
 */
class PH_API PhMediaPlayback {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void pauseTransport();

public:
  PhMediaPlayback();
  ~PhMediaPlayback();

  PhMediaPlayback(const PhMediaPlayback &) = delete;
  PhMediaPlayback &operator=(const PhMediaPlayback &) = delete;

  // The asset to read from: a PhMediaResource or a PhSensorSourceResource;
  // anything else is no source. Returns whether it changed, so the owner can
  // notify its property without repeating the comparison.
  bool setSource(PhRef<PhResource> source);
  PhRef<PhResource> source() const;

  // Which of a device's sensors with a picture, by name; empty is the first.
  // Ignored for a media asset.
  bool setSensor(const std::string &name);
  const std::string &sensor() const;
  // The device's sensors with a picture, one per line (PhMeta::OptionsMethod);
  // empty for a media asset.
  std::string sensorOptions() const;

  // Whether the source is a device read through its sensors (what shows the
  // sensor row; a device with a PhMediaService is not) and whether it has a
  // position (a movie: what shows the transport rows). Neither needs the source
  // open.
  bool isDeviceSource() const;
  bool isPositioned() const;

  // Whether an asset of this type can be a source: a media file, or a device
  // whose preview is a live picture (PhMeta::AssetPreview "media").
  static bool isSourceType(const std::string &typeName);
  // The project's assets that can be a source -- media inputs and devices that
  // show a picture -- as "id\tname" lines (PhMeta::OptionsMethod for the
  // reference).
  static std::string sourceOptions();

  // Follows the owner's lifecycle: leases the resource (which is
  // what starts a live input) and opens what this owns (a movie's playhead).
  void setActive(bool active);
  bool isActive() const;

  // ⚠️ Acquires unconditionally, because for a positioned source **taking the
  // frame is what advances the playhead**. Gating this on frameCount() is
  // circular — nothing advances, the count never changes, and playback stops on
  // whatever frame was showing. Acquire first, then compare.
  //
  // Also re-asks a live resource for its source, since a device or stream name
  // change swaps the capture underneath.
  PhVideoFrame acquire();

  // Rises once per published frame. Compare this against what was last shown:
  // it is an integer, and it stays right when a pool hands the same buffer back
  // at the address an earlier frame had.
  // It never repeats across sources: another source (or the same one opened
  // again) continues above everything the last one counted.
  uint64_t frameCount() const;

  // The playhead, when the open source has one. Null for a live input — there
  // is nothing to position, so a timeline has nothing to conduct either.
  PhTransport *transport() const;

  // ── Authored transport ────────────────────────────────────────────────────
  // Kept here rather than on the source: the source is built when the owner
  // becomes active and released when it stops, so a value chosen in the
  // property panel has to outlive it. A live input accepts these and simply has
  // nowhere to use them. Setters return whether the value changed.
  bool setLoop(bool loop);
  bool loop() const;
  bool setAutoPlay(bool autoPlay);
  bool autoPlay() const;
  bool setPace(const PhPlayPace &pace);
  bool setVolume(float volume);
  float volume() const;
  bool setMute(bool mute);
  bool mute() const;
  // Which mix the source's sound goes to, by name (empty = master).
  bool setAudioBus(const std::string &bus);
  const std::string &audioBus() const;

  // Kept even before a source is active so a serialized component can restore
  // its requested state before onLoad() opens the actual transport.
  bool setPlaying(bool playing);
  bool requestedPlaying() const;

  // Actual state of the currently open transport.
  bool isPlaying() const;
  double duration() const;

  void play();
  void pause();
  void stop();
  void seek(double seconds);

  // Held paused because nobody can see it (the owner's node is inactive), and
  // let go again with whatever it was doing. Not a pause: the authored
  // `playing` is untouched and nothing is saved differently, and a play that
  // arrives meanwhile is kept for when it is let go.
  void setSuspended(bool suspended);
  bool isSuspended() const;

  // Whether frames may come as GPU-ready blocks (HAP) or a decoder's YUV
  // rather than RGBA8 (default true: a texture takes them as they are). A
  // reader of pixels on the CPU turns it off. Takes effect for what is opened
  // next.
  void setAcceptCompressedVideo(bool accept);
};
