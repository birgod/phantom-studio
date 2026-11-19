#include "resource/ai/PhAiModelResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"

#include <filesystem>

struct PhAiModelResource::Impl {
  std::string path;
  size_t fileBytes = 0;
};

PhAiModelResource::PhAiModelResource() : _impl(std::make_unique<Impl>()) {}
PhAiModelResource::~PhAiModelResource() = default;

bool PhAiModelResource::loadSource(const std::string &path) {
  _impl->path = path;
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  _impl->fileBytes = ec ? 0 : static_cast<size_t>(size);
  sourceChanged();
  return true;
}

void PhAiModelResource::sourceMoved(const std::string &newPath) {
  _impl->path = newPath;
}

const std::string &PhAiModelResource::filePath() const { return _impl->path; }

size_t PhAiModelResource::fileBytes() const { return _impl->fileBytes; }

std::string phAiModelFile(const std::string &model) {
  if (model.empty())
    return model;
  auto &engine = PhEngine::getInstance();
  // The resource when it is open; the asset's file when it is not.
  if (auto *resources = engine.findSubsystem<PhResourceServer>())
    if (auto resource = std::dynamic_pointer_cast<PhAiModelResource>(
            resources->getById(model)))
      return resource->filePath();
  if (auto *assets = engine.findSubsystem<PhAssetServer>())
    if (const PhAsset *asset = assets->getById(model)) {
      PhTypeInfo *type = PhTypeRegistry::getTypeByName(asset->typeName);
      if (type && PhTypeRegistry::isDerivedFrom(
                      type, PhTypeRegistry::getType<PhAiModelResource>()))
        return PhAssetServer::resolveSource(*asset);
    }
  return model;
}

std::vector<std::string> phAiModelAssets(const std::string &typeName) {
  std::vector<std::string> ids;
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  if (!assets)
    return ids;
  for (const auto &path : assets->assetPathsOfType(typeName))
    if (const PhAsset *asset = assets->getByPath(path))
      ids.push_back(asset->id);
  return ids;
}

PH_REGISTRATION {
  PhType<PhAiModelResource>("AiModelResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "AI")
      .base_class<PhResource>()
      .readonly_property("filePath", &PhAiModelResource::filePath)
      .meta(PhMeta::Description,
            "Where the model file is: inside the project when it was copied "
            "in, where it lies when it was referenced.")
      .readonly_property("fileBytes", &PhAiModelResource::fileBytes)
      .meta(PhMeta::Description, "How big the model file is, in bytes.");
}
