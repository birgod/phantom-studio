#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <unordered_map>
#include <unordered_set>

// The pictures a scene has been drawn with of those its render textures hold,
// so that one standing still is drawn again when there is another picture and
// not for as long as it shows the texture. Nothing else tells of one: it is
// drawn on the GPU, by another scene as often as not.
//
// Each scene's runtime has one, and it alone uses it.
class PH_API PhPicturesShown {
public:
  // While the scene is asked whether anything in it is live. What is asked on
  // other occasions hears of every texture that it is new.
  class PH_API Look {
  public:
    explicit Look(PhPicturesShown &shown);
    ~Look();
    Look(const Look &) = delete;
    Look &operator=(const Look &) = delete;

  private:
    PhPicturesShown &_shown;
  };
  // While the scene is stepped: the pictures drawn meanwhile are its own.
  class PH_API Step {
  public:
    explicit Step(PhPicturesShown &shown);
    ~Step();
    Step(const Step &) = delete;
    Step &operator=(const Step &) = delete;

  private:
    PhPicturesShown *_before;
  };

  // A render texture's picture is whole: what it goes by from now on, which no
  // other ever had.
  static uint64_t nextPicture();
  // Whether whoever looks has not been drawn with this picture of `texture`.
  // 0 is of one that has none yet.
  static bool isNew(const void *texture, uint64_t picture);

  // Whether the last look met a texture that can tell its pictures apart.
  bool isWatching() const { return !_seen.empty(); }
  // The scene is drawn for a reason of its own.
  void moved() { _rounds = 0; }

private:
  bool look(const void *texture, uint64_t picture);

  std::unordered_map<const void *, uint64_t> _seen;
  // What this look was asked about: a texture not shown any more is let go.
  std::unordered_map<const void *, uint64_t> _asked;
  // Drawn by this scene since it last looked.
  std::unordered_set<uint64_t> _own;
  // How often it was drawn again for nothing but its own pictures. A camera may
  // see the texture another draws after it, or its own, so once is not enough;
  // and each time makes new ones, so it has to end.
  int _rounds = 0;
  bool _sawOwn = false;
  bool _sawOther = false;
};
