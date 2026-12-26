#pragma once

#include "core/PhColor.hpp"
#include "core/PhLease.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhPostProcessChain;
class PhRenderTextureResource;

// A thing drawn at its texture coordinates, made into a texture of it: with a
// border round each part, or what is beside it would come in where the texture
// is seen smaller.
//
//   prepare()   once a frame
//   picture()   to be drawn into
//   render()    after it
class PH_API PhUvPicture {
public:
  // The widest border, in pixels.
  static constexpr int MostBorder = 256;

  PhUvPicture();
  ~PhUvPicture();

  PhUvPicture(const PhUvPicture &) = delete;
  PhUvPicture &operator=(const PhUvPicture &) = delete;

  struct Finish {
    int border = 0; // pixels
    bool flipsX = false;
    bool flipsY = false;
    PhColor background{0.0f, 0.0f, 0.0f, 0.0f}; // where there is nothing
  };

  // For a picture like `into`, graded as `chain` does.
  bool prepare(const PhGpuTexture &into, const PhPostProcessChain &chain);
  PhRenderTextureResource &picture() const;

  // Every pixel of `into`. Outside any pass.
  bool render(PhGpuCommandBuffer &commands, const Finish &finish,
              PhGpuTexture &into);

private:
  PhLease<PhRenderTextureResource> _picture;
  // From each pixel to the nearest covered one: read from one, into the other.
  std::array<std::unique_ptr<PhGpuTexture>, 2> _ways;
};
