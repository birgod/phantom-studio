#pragma once

#include "core/PhColor.hpp"
#include "core/PhLease.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhPostProcessChain;
class PhRenderTextureResource;

// How the pictures of two eyes are laid into one. ⚠️ stereo_picture.frag.hlsl
// counts them too.
enum class PhStereoLayout {
  None, // one eye, in the middle
  SideBySide,
  OverUnder,
  LeftEye,
  RightEye,
  Anaglyph,
  Checkerboard
};

// Whether both eyes are in the picture, each in a half of its own.
PH_API bool phHalvesPicture(PhStereoLayout layout);

// Two eyes' pictures and the one made of them. Each eye's is a whole one, its
// effects and all, so that no light spills from one into the other.
//
//   prepare()   once a frame
//   eye()       to be drawn into, those that draws() says
//   render()    after it
class PH_API PhStereoPicture {
public:
  PhStereoPicture();
  ~PhStereoPicture();

  PhStereoPicture(const PhStereoPicture &) = delete;
  PhStereoPicture &operator=(const PhStereoPicture &) = delete;

  // For a picture like `into`, graded as `chain` does. Squeezed: each eye has
  // the shape of the whole, and is pressed into its half.
  bool prepare(PhStereoLayout layout, bool squeezed, const PhGpuTexture &into,
               const PhColor &clearColor, const PhPostProcessChain &chain);

  bool draws(bool right) const;
  PhRenderTextureResource &eye(bool right) const;

  // Every pixel of `into`. Outside any pass.
  bool render(PhGpuCommandBuffer &commands, PhGpuTexture &into);

private:
  std::array<PhLease<PhRenderTextureResource>, 2> _eyes;
  PhStereoLayout _layout = PhStereoLayout::None;
  bool _squeezed = false;
  PhVector2i _size{0, 0}; // of an eye's
};
