#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class PhImage;
class PhLottieContents;

/**
 * @brief An animation in a Lottie file, as After Effects and others export them
 *
 * It is played as the shapes it is made of, not as pictures: sharp at any
 * size, and drawn by PhVectorRenderer2d like whatever else is on the canvas.
 * ThorVG reads the file and works out each frame; expressions run too, within
 * limits. Sounds are left out.
 *
 * Needs no GPU. One thread at a time may use one of these, and any number of
 * threads one each.
 */
class PH_API PhLottie {
public:
  PhLottie();
  ~PhLottie();
  PhLottie(const PhLottie &) = delete;
  PhLottie &operator=(const PhLottie &) = delete;

  // Files that came with an animation in an archive, by their paths in it.
  using Packed = std::map<std::string, std::string, std::less<>>;
  // The one an animation means by `source`: exporters do not agree on whether
  // the folder is part of the name. Null if there is none.
  static const std::string *find(const Packed &packed, std::string_view source);

  // Takes the text of a .json. Pictures and fonts that are files of their own
  // are read from `folder` and those in it, or are the pictures in `packed`;
  // nothing else is read, nor anything from a network. False, and nothing
  // loaded, if it is no animation.
  bool load(std::string_view json, const std::string &folder = {},
            std::shared_ptr<const Packed> packed = {});
  // The same from a file (PhLottieFile), of several in it the first to be
  // shown, with the theme it is meant to have; project:// paths work.
  bool open(const std::string &path);
  bool isLoaded() const;

  // Whether a .json is such a file, from what it says of itself.
  static bool isOne(std::string_view json);

  // In its own units.
  float width() const;
  float height() const;
  float frameRate() const;
  // Frames may be shown at any time between two, 0 to this.
  float frameCount() const;
  double duration() const; // in seconds

  // A value the file leaves open for whoever shows it, by the name it was
  // given where the file was made (a slot).
  struct Slot {
    enum class Kind { Number, Percent, Point, Color, Text, Gradient, Picture };
    std::string name;
    Kind kind = Kind::Number;
    // The file's own, or its first where it moves: a number (0 to 100 for
    // Percent), a list of two, a list of four for a colour (0 to 1, as seen on
    // screen; the fourth does nothing), a text, a gradient as
    // PhGradient::toPlain() has it, or an empty text for a picture.
    PhVariant value;
  };
  const std::vector<Slot> &openValues() const;
  // Shows these in place of the file's own, by the slots' names. One left out
  // is the file's own again, moving as it does there; one of a name or a kind
  // it does not have is left alone. True if anything is another than before.
  // With a `theme` (PhLottieContents::themed) its values are the file's own.
  // Of a picture the value is not looked at, but what is in `pictures`. Nobody
  // may change one that was given here.
  //
  // How it is put where the file has its own, where that has another shape:
  // all of it in the middle, as large as it is all over the place with what
  // stands out cut off, or pulled to the same shape.
  enum class Fit : uint8_t { Fit, Fill, Stretch };
  struct Picture {
    std::shared_ptr<const PhImage> image;
    Fit fit = Fit::Fit;
    Picture() = default;
    Picture(std::shared_ptr<const PhImage> image, Fit fit = Fit::Fit)
        : image(std::move(image)), fit(fit) {}
  };
  using Pictures = std::map<std::string, Picture>;
  bool setValues(const std::map<std::string, PhVariant> &values,
                 const PhArchive &theme = {}, const Pictures &pictures = {});

  // A part of it that has a name, in seconds from its start. One that is only
  // a moment in the file goes on until the next one.
  struct Marker {
    std::string name;
    double start = 0.0;
    double duration = 0.0;
  };
  const std::vector<Marker> &markers() const; // by their starts

  // What the two above are read from, for the engine: it outlives this.
  std::shared_ptr<const PhLottieContents> contents() const;

  // A frame; one before its start or after its end is the first or the last.
  // Or what is part of the way (0 to 1) from there to another: each place, size
  // and colour is that far between what it is in the two.
  struct Moment {
    float frame = 0.0f;
    float to = 0.0f;
    float way = 0.0f;
    Moment(float frame = 0.0f) : frame(frame) {}
    Moment(float from, float to, float way) : frame(from), to(to), way(way) {}
    bool operator==(const Moment &) const = default;
  };
  // Draws what is seen then over what is on the canvas. `transform` leads from
  // its own units to the canvas. Cut to its own size.
  void draw(const Moment &moment, PhVectorCanvas2d &canvas,
            const PhVectorCanvas2d::Transform &transform);
  // The same, as large as the canvas.
  void draw(const Moment &moment, PhVectorCanvas2d &canvas);

  // Which of the layers of these names have the point, in its own units, in
  // the box around what is seen of them then, turned as they are.
  std::set<std::string> layersAt(const Moment &moment, const PhVector2f &point,
                                 const std::vector<std::string> &names);

  // The pictures it names that are not beside it: they are left out.
  std::vector<std::string> missingPictures() const;

  // Expressions given up so far, because they did not come to an end or took
  // too much: what they are for stays as it is without them.
  uint32_t abandonedExpressions() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
