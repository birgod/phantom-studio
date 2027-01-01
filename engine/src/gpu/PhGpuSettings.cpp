#include "gpu/PhGpuSettings.hpp"

#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhEnum<PhMsaaMode>("MsaaMode")
      .module("Gpu")
      .value("Auto", PhMsaaMode::Auto)
      .value("Off", PhMsaaMode::Off)
      .value("X2", PhMsaaMode::X2)
      .value("X4", PhMsaaMode::X4)
      .value("X8", PhMsaaMode::X8);

  PhType<PhGpuSettings>("GpuSettings")
      .module("Gpu")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Rendering")
      .property("msaa", &PhGpuSettings::msaa)
      .meta(PhMeta::Description,
            "Multisampling. Takes effect the next time the GPU device is "
            "created.")
      .property("meshError", &PhGpuSettings::meshError)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 8.0f)
      .meta(PhMeta::Description,
            "A model far away is drawn with fewer triangles, nowhere off by "
            "more than this many pixels. 0 draws all of its triangles.")
      .property("coarserWhileMoving", &PhGpuSettings::coarserWhileMoving)
      .meta(PhMeta::Description,
            "While the view or something in it is being moved in the editor, "
            "models are drawn with fewer triangles still if the GPU cannot "
            "keep up. Once it rests the picture is drawn in full. Not while "
            "the scene plays, nor in what goes out.")
      .property("occlusionCulling", &PhGpuSettings::occlusionCulling)
      .meta(PhMeta::Description,
            "What is hidden behind walls and other large solid things is not "
            "drawn. The picture is the same without it, only slower where "
            "there is much behind them.")
      .property("compressTextures", &PhGpuSettings::compressTextures)
      .meta(PhMeta::Description,
            "The editor has the textures of models compressed for the GPU, as "
            "an export does: they take a quarter of the memory and load "
            "sooner, and differ from their files by next to nothing. That is "
            "done in the background when a model is opened for the first "
            "time. Takes effect the next time a model is opened.");
}
