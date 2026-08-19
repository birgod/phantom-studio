#pragma once

#include <PhMediaResource.hpp>
#include <PhVideoFrame.hpp>
#include <memory>
#include <string>

// An NDI stream as a project resource.
//
// The same two levels as the webcam -- a media resource that owns the capture,
// and texture/graph consumers that reference it -- because a resource is what
// this engine references things by: PhResourceRef, the property panel's picker,
// asset serialization. A live source referenced by bare name would be the one
// thing outside all of that.
//
// The duplicate-name hazard that shape invites (two resources naming one
// stream, so two connections to it) is answered underneath instead: the
// receiver comes from PhNdiSources, keyed by name, so two resources naming one
// stream share one connection.
class PhNdiInputResource : public PhMediaResource {
public:
  PhNdiInputResource();
  ~PhNdiInputResource() override;

  PhNdiInputResource(const PhNdiInputResource &) = delete;
  PhNdiInputResource &operator=(const PhNdiInputResource &) = delete;

  // Empty means the first source found, which is what a single-sender setup
  // wants and what a fresh resource should do rather than nothing.
  void setSourceName(const std::string &name);
  std::string getSourceName() const;

  // Streams on the network, for the property panel's dropdown.
  std::string getSourceListStr() const;

  bool isReceiving() const;
  // Rises once per received frame; consumers compare it to know there is
  // something new without touching the pixels.
  uint64_t frameCount() const;
  PhVideoFrame acquireFrame() const;

  // Interleaved float audio received since the last call.
  int readAudio(float *out, int frames, int channels);

  // The shared receiver. Two resources naming one stream already share one
  // connection (PhNdiSources), so this hands out what is running.
  std::shared_ptr<PhMediaSource> openSource() override;

  // A capture: a stream has only "now", nothing to seek to.
  bool isPositioned() const override { return false; }

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
