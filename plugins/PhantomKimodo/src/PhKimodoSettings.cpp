#include "PhKimodoSettings.hpp"

#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsServer.hpp>

std::string phKimodoModelDirectory() {
  const auto *s = PhSettingsServer::section<PhKimodoSettings>();
  if (s && !s->modelDirectory.empty())
    return PhFilePath::resolveString(s->modelDirectory);
  return PhFilePath::toUtf8(PhFilePath::cacheRoot() / "kimodo" / "models");
}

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
      .begin_enum<PhKimodoTextQuantization>("KimodoTextQuantization")
      .value("Q8_0", PhKimodoTextQuantization::Q8_0)
      .value("Q4_K_M", PhKimodoTextQuantization::Q4_K_M)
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
            "100).")
      .property("modelDirectory", &PhKimodoSettings::modelDirectory)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(PhMeta::Description,
            "Where Download Models (on a Kimodo Motion asset) puts the "
            "weights, about 6-9 GB. Empty: this computer's cache. The motion "
            "model and text encoder above are set to what it downloads.")
      .property(
          "textQuantization",
          [](const PhKimodoSettings &s) {
            return static_cast<int>(s.textQuantization);
          },
          [](PhKimodoSettings &s, int v) {
            s.textQuantization = static_cast<PhKimodoTextQuantization>(v);
          })
      .meta(PhMeta::Enum, "KimodoTextQuantization")
      .meta(
          PhMeta::Description,
          "The text encoder Download Models fetches: Q8_0 (8.1 GB) is Kimodo's "
          "own; Q4_K_M (5.1 GB) is smaller, for a computer short of memory.");
}
