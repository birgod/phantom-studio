#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "PhUsdMaterialX.hpp"
#include "PhUsdShading.hpp"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/timeCode.h>
#include <pxr/usd/usdShade/material.h>

// A material, and what it reads of the mesh it is on.
struct PhUsdSurface {
  int material = -1;   // in Ph3dDecodeResult
  PhUsdCoordinates uv; // of no name: it reads none
  // What the maps of PhUvPlacement::uvSet 1 lie by.
  std::optional<PhUsdCoordinates> secondUv;
  // The primvar its colour is; empty when it has one of its own.
  pxr::TfToken colorSet;
};

// The path without its leading slash: a part's key.
std::string phUsdKey(const pxr::SdfPath &path);

// Reads materials, said with MaterialX or as a UsdPreviewSurface, into a
// result's tables, once each.
class PhUsdMaterials {
public:
  // `metres` is one of the stage's units.
  PhUsdMaterials(std::string filepath, pxr::UsdTimeCode time, double metres,
                 Ph3dDecodeResult &out);
  ~PhUsdMaterials();

  const PhUsdSurface &surfaceOf(const pxr::UsdShadeMaterial &material);

private:
  struct Image;
  struct Channel;
  using Texture = PhUsdTexture;
  using Input = PhUsdInput;

  PhUsdSurface read(const pxr::UsdShadeMaterial &material);
  PhUsdSurface make(const pxr::UsdShadeMaterial &material,
                    const PhUsdShaded &shaded);
  PhUsdShaded previewSurface(const pxr::UsdShadeShader &shader);
  Input inputOf(const pxr::UsdShadeShader &shader, const char *name);
  // The picture a texture's shader names; empty when there is none to read.
  std::string fileOf(const pxr::UsdShadeShader &shader);
  // With `data`, a picture of light is taken as numbers.
  std::shared_ptr<const Image> imageAt(const std::string &path, bool data);
  Channel channelOf(const Texture &texture, int at, bool color,
                    float scale = 1.0f);

  int baseColorMap(const Input &color, const Input &opacity, bool usesAlpha,
                   const std::string &key, PhColor &factor);
  int emissionMap(const Input &color, const std::string &key, PhColor &factor);
  int metalnessRoughnessMap(const Input &metalness, const Input &roughness,
                            const std::string &key);
  int normalMap(const Input &normal, const std::string &key);
  // One the engine reads a number from that channel of.
  int numberMap(const Input &number, int channel, const std::string &key);
  int fuzzColorMap(const Input &color, const Input &weight,
                   const std::string &key, PhColor &factor);
  // The roughness and anisotropy of a surface that is smoother one way than the
  // other, in OpenPBR's numbers: textures where they are not the same all over.
  void setStretch(const PhUsdShaded &shaded, Ph3dDecodeMaterial &made);
  void setCoatStretch(const PhUsdShaded &shaded, Ph3dDecodeMaterial &made);

  int addFile(const Texture &texture, const Image &image);
  // The channels side by side, as large as the largest.
  static std::vector<uint8_t> pixelsOf(const std::vector<Channel> &channels,
                                       int &width, int &height);
  int addPixels(const Texture &like, const std::vector<uint8_t> &pixels,
                int width, int height, const std::string &key);
  int addMade(const Texture &like, const std::vector<Channel> &channels,
              const std::string &key);
  int add(Ph3dDecodeTexture texture, const Texture &like,
          const std::string &key);
  static std::string fileKey(const std::string &path);

  std::string _filepath;
  pxr::UsdTimeCode _time;
  float _metres;
  Ph3dDecodeResult &_out;
  PhUsdMaterialX _materialX;
  std::map<pxr::SdfPath, PhUsdSurface> _surfaces;
  std::map<std::string, std::shared_ptr<const Image>> _images;
  std::map<std::tuple<const Image *, PhTextureWrap, PhTextureWrap>, int> _files;
  std::set<std::string> _keys;
};
