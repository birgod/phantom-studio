#include "PhKimodoSettings.hpp"
#include <PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhKimodoSettings>("KimodoSettings")
      .module("Kimodo")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "AI")
      .begin_enum<PhKimodoSettings::Device>("KimodoDevice")
      .value("Auto", PhKimodoSettings::Device::Auto)
      .value("CPU", PhKimodoSettings::Device::Cpu)
      .value("Vulkan", PhKimodoSettings::Device::Vulkan)
      .end_enum()
      .property("motionModel", &PhKimodoSettings::motionModel)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Kimodo motion models (*.gguf)")
      .meta(
          PhMeta::Description,
          "The motion model: a converted Kimodo checkpoint "
          "(kimodo-soma-rp-v1.1-f32.gguf for people, kimodo-g1-rp-v1-f32.gguf "
          "for the Unitree G1). Only the SOMA and G1 checkpoints may be used "
          "commercially; the SMPL-X one is for research only.")
      .property("textEncoder", &PhKimodoSettings::textEncoder)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Kimodo text encoders (*.gguf)")
      .meta(PhMeta::Description,
            "The text encoder: Llama-3-Kimodo-<quantization>.gguf, with "
            "tokenizer.gguf beside it. Built with Meta Llama 3; its licence "
            "applies.")
      .property(
          "device",
          [](const PhKimodoSettings &s) { return static_cast<int>(s.device); },
          [](PhKimodoSettings &s, int v) {
            s.device = static_cast<PhKimodoSettings::Device>(v);
          })
      .meta(PhMeta::Enum, "KimodoDevice")
      .meta(PhMeta::Description,
            "Where generation runs: Vulkan (any GPU) or the CPU. Auto: Vulkan "
            "when there is a device. Read when the model loads.")
      .property("cpuThreads", &PhKimodoSettings::cpuThreads)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 64)
      .meta(PhMeta::Description,
            "Threads on the CPU. 0: a share of this machine's, so the scenes "
            "keep their frame rate.")
      .property("diffusionSteps", &PhKimodoSettings::diffusionSteps)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 200)
      .meta(PhMeta::Description,
            "Denoising steps per generation, when a node does not say: more "
            "is finer and slower, in proportion (Kimodo's own default is "
            "100).");
}
