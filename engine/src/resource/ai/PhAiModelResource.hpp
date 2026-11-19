#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

// A model file a provider runs on this machine: a GGUF for Llama, a ggml file
// for Whisper. Holds where the file is -- the provider that runs it loads it,
// once, when it is first asked to.
//
// An asset like any other, so it is imported the way any file is: copied into
// the project, which then opens anywhere with its model, or referenced where
// it lies, which keeps a several-gigabyte file out of the project. What a node
// or a session names is the asset's id (phAiModelFile turns it into the file).
//
// Not constructible: a plugin derives one per kind of file and names its
// extensions, so the file type belongs to the provider that can run it.
class PH_API PhAiModelResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAiModelResource();
  ~PhAiModelResource() override;

  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  const std::string &filePath() const;
  // The file's size, as it was when named. The provider holds the loaded
  // model, so contentBytes() says nothing for it.
  size_t fileBytes() const;

protected:
  // A derived type reads what it needs to know of the file (its header) here.
  virtual void sourceChanged() {}
};

// The file a model setting names: a model asset's id is its file; anything
// else stands as it is (a path, or the name of a model an API runs).
PH_API std::string phAiModelFile(const std::string &model);

// The ids of the project's model assets of a type (or derived from it), in
// path order.
PH_API std::vector<std::string> phAiModelAssets(const std::string &typeName);
