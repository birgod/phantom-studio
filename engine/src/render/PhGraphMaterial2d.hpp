#pragma once

#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMaterial2d.hpp"
#include "render/PhShaderGraphInputs.hpp"

#include <memory>
#include <string>
#include <vector>

struct PhShaderGraphProgram;

// Draws with a compiled layer graph (PhShaderGraphProgram::Shading::Layer):
// what PhShapeRenderer2d is given, for one draw or for many alike.
class PH_API PhGraphMaterial2d : public PhMaterial2d {
public:
  using Given = PhShaderGraphInputs::Given;

  // `given` may be none (prepare): then every value is the graph's own.
  explicit PhGraphMaterial2d(
      std::shared_ptr<const PhShaderGraphProgram> program,
      std::shared_ptr<const Given> given = nullptr);

  // How large what is drawn is, in the layer's own units.
  PhVector2f size{1.0f, 1.0f};
  // The moment drawn (PhScene::contentTime).
  double time = 0.0;
  // The UV rewrite of the draw (PhShapeDraw2d): the graph is told where on the
  // layer a pixel is, whatever part of the picture is there.
  PhRectf source{0.0f, 0.0f, 1.0f, 1.0f};
  bool flipHorizontal = false;
  bool flipVertical = false;

  const std::shared_ptr<const PhShaderGraphProgram> &program() const {
    return _program;
  }

  // PhCompiledGraphResource::Drawing, for a graph drawn with this.
  static void prepare(const PhShaderGraphProgram &program);
  static void drop(const std::string &shader);

  const char *shaderKey() const override;
  const char *vertShaderPath() const override;
  const char *fragShaderPath() const override { return _fragment.c_str(); }
  bool usesTexture() const override;
  bool showsSourceTexture() const override { return usesTexture(); }
  std::vector<ExtraTexture> extraTextures() const override;
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;

private:
  std::shared_ptr<const PhShaderGraphProgram> _program;
  std::shared_ptr<const Given> _given;
  std::string _fragment;
};
