#pragma once

#include "animation/PhLottie.hpp"
#include "animation/PhLottieFile.hpp"
#include "core/PhDiagnostic.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResource.hpp"

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// An animation of shapes from a Lottie file (PhLottie says what of one is
// read), or several of them (PhLottieFile), sharp at any size: shown in a layer
// by Lottie (PhLottieLayerComponent). This is the file, and not a player of it.
class PH_API PhLottieResource : public PhResource {
public:
  PhLottieResource();
  ~PhLottieResource() override;

  PhLottieResource(const PhLottieResource &) = delete;
  PhLottieResource &operator=(const PhLottieResource &) = delete;

  // An animation of the file as it was read.
  class PH_API File {
  public:
    File(PhLottieFile::Animation animation, std::string folder,
         std::shared_ptr<const PhLottie::Packed> packed);
    ~File();
    // As an archive lists it. Empty for that of a .json.
    const std::string &name() const { return _name; }
    bool isValid() const { return _size.x() > 0.0f; }
    const PhVector2f &size() const { return _size; }
    double duration() const { return _duration; }
    float frameRate() const { return _frameRate; }
    const std::vector<std::string> &missing() const { return _missing; }
    const std::vector<PhLottie::Marker> &markers() const { return _markers; }
    // The values it leaves open, as a widget lists them (PhMeta::Widget
    // "parameters").
    const PhVariant &parameters() const { return _parameters; }
    size_t bytes() const { return _json.size(); }
    const std::string &json() const { return _json; }
    // Where it is, with its pictures and fonts. Empty if it came in an archive.
    const std::string &folder() const { return _folder; }
    // One for each player, which has it to itself: it is at a moment of its
    // own. From any thread. The first is at hand; another one is read anew.
    std::shared_ptr<PhLottie> open() const;

  private:
    std::string _name, _json, _folder;
    std::shared_ptr<const PhLottie::Packed> _packed;
    PhVector2f _size{0.0f, 0.0f};
    double _duration = 0.0;
    float _frameRate = 0.0f;
    std::vector<std::string> _missing;
    std::vector<PhLottie::Marker> _markers;
    PhVariant _parameters;
    mutable std::mutex _mutex;
    mutable std::shared_ptr<PhLottie> _first;
  };
  // The one of that name, or the one to be shown first if there is none of it.
  // Null where there is none at all, or not yet. Replaced whole: one already
  // taken stays as it was. From any thread.
  std::shared_ptr<const File> file(const std::string &name = {}) const;
  // Their names, where the file has more than one.
  std::vector<std::string> animations() const;

  // Whether the file at `path` is such a one (PhMeta::ClaimsFile).
  static bool claimsFile(const std::string &path);

  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  // Of the one to be shown first.
  // As the file gives it, in its units, which are pixels. (0, 0) without one.
  PhVector2f size() const;
  double duration() const; // in seconds
  float frameRate() const;
  std::vector<std::string> markers() const;
  // Which of its pictures are not there, or why it could not be read.
  PhDiagnostic status() const;

  bool loadsInBackground() const override;
  size_t contentBytes() const override;
  bool canReleaseContent() const override;

protected:
  void onLoad() override;
  void onReload() override;
  void onEdited() override;
  void onUnload() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
