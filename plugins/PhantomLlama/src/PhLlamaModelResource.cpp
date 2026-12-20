#include "PhLlamaModelResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhLlamaModelResource>("LlamaModelResource")
      .module("Llama")
      .typeMeta(PhMeta::Category, "AI")
      .constructor<>()
      .base<PhAiModelResource>()
      .typeMeta(PhMeta::Extensions, "gguf");
}
