#pragma once

#include "reflection/PhApi.hpp"
#include "resource/graph/PhLayerShaderResource.hpp"

#include <optional>
#include <string>

// How a 2D layer looks, written in GLSL as others publish it: ISF (the
// Interactive Shader Format of VDMX and others) or Shadertoy. A layer draws
// with it as with a graph of nodes (PhLayerShaderResource), and sets what it
// names.
//
// Its model is the text, as it is in the file: {text, vertex}, the second being
// the .vs file some ISF shaders have beside theirs.
class PH_API PhGlslShaderResource : public PhLayerShaderResource {
public:
  PhGlslShaderResource();
  ~PhGlslShaderResource() override;

  static constexpr const char *kFamily = "glsl";
  std::string graphFamily() const override { return kFamily; }

  // Any thread.
  std::string text() const;
  // Compiled as it is edited; unsaved until saveSource.
  void setText(const std::string &text);

  // What a new one's file holds (PhMeta::NewFile).
  static std::string newFile(const std::string &variant);

protected:
  std::optional<PhArchive> readModel(const std::string &file) const override;
  bool writeModel(const std::string &file,
                  const PhArchive &model) const override;
};
