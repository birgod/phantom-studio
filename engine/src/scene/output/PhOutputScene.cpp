#include "PhOutputScene.hpp"
#include "PhReflection.hpp"

PhOutputScene::PhOutputScene() : PhScene2d(SceneType::Output) {}
PhOutputScene::~PhOutputScene() = default;

PH_REGISTRATION {
  PhType<PhOutputScene>("OutputScene")
      .module("SceneOutput")
      .constructor<>()
      .base_class<PhScene2d>()
      .type_meta(PhMeta::SceneKind, "Output")
      .type_meta(PhMeta::AssetIcon, "device-tv")
      .type_meta(PhMeta::AssetColor, "#c586c0");
}
