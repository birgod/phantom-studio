#include "PhLlamaModelResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhLlamaModelResource>("LlamaModelResource")
      .module("Llama")
      .type_meta(PhMeta::Category, "AI")
      .constructor<>()
      .base_class<PhAiModelResource>()
      .type_meta(PhMeta::Extensions, "gguf");
}
