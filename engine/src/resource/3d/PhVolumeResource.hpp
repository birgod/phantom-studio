#pragma once

#include "codec/volume/PhVolumeCodec.hpp"
#include "core/PhSnapshot.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

// Which way is up in a file: Houdini has Y, Blender Z.
enum class PhVolumeUpAxis {
  Auto, // as whoever wrote it has it, where the file says who did
  Y,
  Z,
};

// Smoke, a fire, a cloud or a shape worked out elsewhere (Houdini, Blender,
// EmberGen), from a .vdb or from numbered ones, a frame each (PhFileSequence).
// What is in them is read by whoever shows it, as it is needed; here is what
// there is.
class PH_API PhVolumeResource : public PhResource {
public:
  PhVolumeResource();
  ~PhVolumeResource() override;

  struct Film {
    std::vector<std::string> files; // a frame each
    // Of all of them together: each channel with the box it ever fills, and the
    // smallest cells it has.
    PhVolumeContents contents;
  };
  // Whole: a reload replaces it. Empty until it is loaded.
  std::shared_ptr<const Film> film() const { return _film.get(); }

  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const { return _sourcePath; }
  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;
  // Takes in the files numbered like it. Off, the one file alone.
  void setSequence(bool isSequence);
  bool isSequence() const { return _isSequence; }
  // Frames a second. A .vdb does not say.
  void setFrameRate(double rate);
  double frameRate() const { return _frameRate; }
  void setUpAxis(PhVolumeUpAxis axis);
  PhVolumeUpAxis upAxis() const { return _upAxis; }
  // By the above and the file: Z is up.
  bool isZUp() const;

  int frameCount() const { return static_cast<int>(film()->files.size()); }
  double duration() const; // seconds
  // It has shapes alone, and no smoke: a liquid, a rock. Its surface is what
  // there is to see (PhVolumeMeshComponent3d).
  bool isShape() const;
  // The names of the channels, and what each is.
  std::string channels() const;
  // Why it did not read, when it did not.
  std::string problem() const;

  // Whether the file at `path` is one to come by: not when it is a later one of
  // some that are one (PhMeta::ClaimsFile).
  static bool claimsFile(const std::string &path);

  bool loadsInBackground() const override { return !_sourcePath.empty(); }

protected:
  void onLoad() override;
  void onReload() override { onLoad(); }
  void onEdited() override;
  void onUnload() override;

private:
  std::string _sourcePath;
  bool _isSequence = true;
  double _frameRate = 24.0;
  PhVolumeUpAxis _upAxis = PhVolumeUpAxis::Auto;
  // What was read last: an edit reads again only what moved off it.
  std::string _readPath;
  bool _readSequence = true;
  PhSnapshot<Film> _film;
  PhSnapshot<std::string> _problem;
};
