#include "resource/graph/PhGlslShaderResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchive.hpp"

#include <filesystem>

namespace fs = std::filesystem;

namespace {

std::optional<std::string> contentOf(const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return std::nullopt;
  return file.readAll();
}

} // namespace

PhGlslShaderResource::PhGlslShaderResource() = default;
PhGlslShaderResource::~PhGlslShaderResource() = default;

std::string PhGlslShaderResource::text() const {
  return model().value("text", "");
}

void PhGlslShaderResource::setText(const std::string &text) {
  PhArchive changed = model();
  if (!changed.isObject())
    changed = PhArchive::object();
  changed["text"] = PhArchive(text);
  if (setModel(std::move(changed)))
    notifyPropertyChanged("text");
}

std::optional<PhArchive>
PhGlslShaderResource::readModel(const std::string &file) const {
  std::optional<std::string> text = contentOf(file);
  if (!text)
    return std::nullopt;
  PhArchive model = PhArchive::object({{"text", std::move(*text)}});
  fs::path beside = PhFilePath::fromUtf8(file);
  beside.replace_extension("vs");
  const std::string vertex = PhFilePath::toUtf8(beside);
  if (PhFile::exists(vertex))
    if (std::optional<std::string> found = contentOf(vertex))
      model["vertex"] = PhArchive(std::move(*found));
  return model;
}

bool PhGlslShaderResource::writeModel(const std::string &file,
                                      const PhArchive &model) const {
  PhFile out(file);
  return out.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text) &&
         out.write(model.value("text", ""));
}

std::string PhGlslShaderResource::newFile(const std::string &variant) {
  (void)variant;
  return R"(/*{
    "DESCRIPTION": "The layer's picture, tinted by a wave",
    "ISFVSN": "2",
    "INPUTS": [
        { "NAME": "inputImage", "TYPE": "image" },
        { "NAME": "tint", "TYPE": "color", "DEFAULT": [0.2, 0.6, 1.0, 1.0] },
        { "NAME": "amount", "TYPE": "float", "DEFAULT": 0.5, "MIN": 0.0, "MAX": 1.0 }
    ]
}*/

void main()
{
    vec2 uv = isf_FragNormCoord;
    vec4 color = IMG_NORM_PIXEL(inputImage, uv);
    float wave = 0.5 + 0.5 * sin(uv.x * 6.2832 + TIME);
    gl_FragColor = vec4(mix(color.rgb, tint.rgb, amount * wave), max(color.a, amount));
}
)";
}

PH_REGISTRATION {
  PhType<PhGlslShaderResource>("GlslShaderResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "How a 2D layer looks, written in GLSL: an ISF shader, or one "
                "of Shadertoy's. Layers draw with it over their picture or "
                "instead of one, each with values of its own.")
      .constructor<>()
      .base<PhLayerShaderResource>()
      .typeMeta(PhMeta::Extensions, "fs isf glsl frag shadertoy")
      .typeMeta(PhMeta::Companions, "vs")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::CreatesSourceFile)
      .typeMeta(PhMeta::NewFile, "newFile")
      .typeMeta(PhMeta::AssetEditor, "text")
      // Its text is, and no graph.
      .typeMeta(PhMeta::EditedIn, "")
      .typeMeta(PhMeta::AssetIcon, "code")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .typeMeta(PhMeta::UsesProviders, "shaderGraph")
      .property("text", &PhGlslShaderResource::text,
                &PhGlslShaderResource::setText)
      .meta(PhMeta::Widget, "code")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The shader as it is written: ISF, with its JSON in the first "
            "comment, or Shadertoy's, with a mainImage.")
      .staticMethod("newFile", &PhGlslShaderResource::newFile)
      .params({"variant"})
      .meta(PhMeta::Description, "What a new shader's file holds.");
}
