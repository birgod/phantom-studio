#pragma once

#include "core/PhImage.hpp"
#include "core/PhLightCurve.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

// Which of its codes a video picture uses. Files and signals are often wrong
// about it: a camera's log is often put on all of them, in a ProRes or on an
// SDI cable that says video range.
enum class PhVideoLevels : uint8_t {
  Auto,  // what the file or the signal says
  Video, // black on 16 and white on 235 of 255 (64 and 940 of 1023)
  Full,  // all of them
};

// How the pictures of a movie or a live input are to be read where a person
// overrules what they say of themselves: what the asset was told
// (PhVideoReadingSettings), shared with everyone who shows them, so that a
// change shows in what is playing. Any thread.
class PhVideoReading {
public:
  struct Choice {
    // What the signal stands for; null for what the picture says.
    std::shared_ptr<const PhLightCurve> light;
    PhVideoLevels levels = PhVideoLevels::Auto;
    // With `light` and Full, the same for an RGB picture someone made on the
    // way here by taking its codes for video range (PhLightCurve::ofExpanded).
    std::shared_ptr<const PhLightCurve> lightOfExpanded;

    bool operator==(const Choice &) const = default;

    PhYuvEncoding encoding(PhYuvEncoding said) const {
      if (levels != PhVideoLevels::Auto)
        said.fullRange = levels == PhVideoLevels::Full;
      return said;
    }

    // `image` read so: the same pixels, or `image` itself when nothing is
    // overruled. `expanded` says that an RGB one was made from video range.
    std::shared_ptr<const PhImage> read(std::shared_ptr<const PhImage> image,
                                        bool expanded = false) const {
      if (!image || *this == Choice{})
        return image;
      const bool undo =
          expanded && lightOfExpanded && !phIsYuvFormat(image->format());
      const PhYuvEncoding as = encoding(image->yuvEncoding());
      return PhImage::reread(std::move(image), as,
                             undo ? lightOfExpanded : light);
    }
  };

  void set(Choice choice) {
    const std::lock_guard lock(_mutex);
    if (_choice == choice)
      return;
    _choice = std::move(choice);
    ++_revision;
  }
  // `revision` is another number after every change.
  Choice get(uint64_t *revision = nullptr) const {
    const std::lock_guard lock(_mutex);
    if (revision)
      *revision = _revision;
    return _choice;
  }

private:
  mutable std::mutex _mutex;
  Choice _choice;
  uint64_t _revision = 0;
};

// An RGBA8 picture's signal, which `curve` says the light of, made the SDR
// picture an SDR output shows (PhImageOps::lightCurveToSdr), on a few threads:
// one takes longer over a large picture than a frame lasts.
bool phLightCurveToSdr(PhImage &picture, const PhLightCurve &curve);

// The pixels of a picture with a light curve, for who reads them: RGBA8, as
// above. Null when it cannot be read.
std::shared_ptr<const PhImage>
phPixelsByLightCurve(const std::shared_ptr<const PhImage> &picture);
