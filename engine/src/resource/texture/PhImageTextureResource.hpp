#pragma once

#include "core/PhDiagnostic.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <memory>
#include <string>

class PhImage;

// What an exported project has of a picture, and the editor of one that is
// inside a model (PhPictureCompressor). Any other is as its file has it here.
enum class PhTextureCompression {
  // In blocks the GPU samples as they are, when only materials of surfaces use
  // it: there it takes a quarter of the memory, and does not shimmer from afar.
  Auto,
  // As its file has it.
  None,
  // In such blocks whatever uses it, as what it is on a surface: a colour, the
  // way it faces, or a number a channel (roughness, a mask).
  Color,
  Normal,
  Data,
};

class PH_API PhImageTextureResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhImageTextureResource(PhTextureWrap wrap = PhTextureWrap::Repeat);
  ~PhImageTextureResource() override;

  PhImageTextureResource(const PhImageTextureResource &) = delete;
  PhImageTextureResource &operator=(const PhImageTextureResource &) = delete;
  PhImageTextureResource(PhImageTextureResource &&) = delete;
  PhImageTextureResource &operator=(PhImageTextureResource &&) = delete;

  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const;

  // What the numbers in the file are in, by a name the colour configuration
  // knows ("ACEScg", "ARRI LogC4"): the texture then holds the light they stand
  // for, whatever the file says of itself. Empty for what the file says.
  // Pixels that are not from a file are never converted.
  std::string colorSpace() const;
  void setColorSpace(const std::string &name);
  bool hasColorSpace() const;
  // For an exported project; not of a picture in a colour space of its own.
  PhTextureCompression compression() const;
  void setCompression(PhTextureCompression compression);
  // For the panel, one a line, the empty name first.
  std::string colorSpaceOptions() const;
  // With smaller copies of itself, so that it is smooth where it is seen small
  // or at a slant; a third more video memory. Those of a file's picture are
  // averaged as a colour is, as light and as much as it is seen, unless it is
  // used as something else (PhMeta::PictureUse) or compression() says that it
  // is; those of others as the GPU does it, which averages the numbers.
  bool mipmaps() const { return isMipmapped(); }
  void setMipmaps(bool enabled);

  // Whether the colour space could be used.
  PhDiagnostic status() const;

  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  void setImage(std::shared_ptr<PhImage> image);
  std::shared_ptr<const PhImage> image() const;
  // The same image as a mutable alias, for the reflected API only: PhVariant
  // cannot hold a const shared_ptr (it erases the type through void). C++
  // callers use image() -- a texture's pixels are not theirs to write.
  std::shared_ptr<PhImage> imageMutable() const;

  // Thread-safe live push: store a new frame from any thread; the owner thread
  // swaps it in and re-uploads to the GPU during update(). Turns this texture
  // "live" so a scene keeps redrawing while stopped. Used to drive a texture
  // from a node graph (PhImageToTextureNode) or other producers.
  // Const: a texture reads what it is handed. Live sources lend frames they
  // still own (and recycle), so nothing here may write through it.
  void pushImage(std::shared_ptr<const PhImage> image);

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override;
  // A file's pixels are decoded and uploaded on a loading thread, and swapped
  // in whole: a draw shows the picture before (or the material's stand-in)
  // until then. A picture handed over in code is uploaded where it is drawn.
  bool loadsInBackground() const override;
  // The image as readable pixels: a pushed video frame may be one the GPU
  // reads as it is (blocks, YUV), and an EXR or HDR file is light rather than
  // a picture for display. Either is converted here -- once per frame, and
  // only for whoever asks; image() has what is drawn.
  std::shared_ptr<const PhImage> acquireImage() const override;

  // Pixels as the container this texture belongs to read them from its file
  // (an image inside a model): let go while nothing draws it, and put back by
  // the container when something does. setImage makes them this texture's
  // own again, which nothing can read back.
  void setImageFromOwner(std::shared_ptr<PhImage> image);
  // Its pixels were let go and its container is to put them back.
  bool needsOwnerContent() const;

  // The pixels read from its file are let go when nothing draws it (the GPU
  // copy went with the last holder already) and read again when something
  // does; a picture handed over in code or pushed live is not.
  size_t contentBytes() const override;
  bool canReleaseContent() const override;
  bool usesColorManagement() const override;
  void usedThrough(const PhPropertyInfo &property) override;

protected:
  void onUnload() override;
  void onLoad() override;
  void onReload() override;
  void onEdited() override;
  void onEnable() override;
  void onDisable() override;

private:
  // Whether it is a colour, by what it is said to be or else by its uses.
  bool isColor() const;
  // Its mipmaps anew after a change of that.
  void averageAgain(bool wasColor);
  // Whether its container compressed it as `compression` says not to.
  bool hasOtherBlocks() const;
  // Whether its container made mipmaps it is not to have, or none it needs.
  bool hasOtherMipmaps() const;
  // Has the container put it back as it is to be.
  void askOwnerAgain();
  // The file's pixels, decoded now, in place of the ones before.
  void readSource();
  // Whether the pixels are what reading the file now would give.
  bool sourceIsRead() const;
  // Up to the GPU on a loading thread, and swapped in; once at a time.
  void uploadInBackground();
  void uploadNow();
};
