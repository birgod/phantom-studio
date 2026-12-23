#include "audio/plugin/PhAudioPluginModule.hpp"

#include "os/PhFilePath.hpp"

#include <filesystem>
#include <map>
#include <mutex>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_loadso.h>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif

struct PhAudioPluginModule::Impl {
  std::string path;
  SDL_SharedObject *code = nullptr;
#ifdef __APPLE__
  CFBundleRef bundle = nullptr;
#endif
};

PhAudioPluginModule::PhAudioPluginModule() : _impl(std::make_unique<Impl>()) {}

PhAudioPluginModule::~PhAudioPluginModule() {
  if (_impl->code)
    SDL_UnloadObject(_impl->code);
#ifdef __APPLE__
  if (_impl->bundle)
    CFRelease(_impl->bundle);
#endif
}

std::shared_ptr<PhAudioPluginModule>
PhAudioPluginModule::load(const std::string &path, std::string &why) {
  static std::mutex mutex;
  static std::map<std::string, std::weak_ptr<PhAudioPluginModule>> loaded;
  std::lock_guard lock(mutex);
  if (auto held = loaded[path].lock())
    return held;

  std::shared_ptr<PhAudioPluginModule> module(new PhAudioPluginModule());
  module->_impl->path = path;
  std::string file = path;
#ifdef __APPLE__
  if (std::filesystem::is_directory(PhFilePath::fromUtf8(path))) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8 *>(path.data()),
        static_cast<CFIndex>(path.size()), true);
    module->_impl->bundle = url ? CFBundleCreate(nullptr, url) : nullptr;
    if (url)
      CFRelease(url);
    CFURLRef code = module->_impl->bundle
                        ? CFBundleCopyExecutableURL(module->_impl->bundle)
                        : nullptr;
    char buffer[4096];
    if (!code ||
        !CFURLGetFileSystemRepresentation(
            code, true, reinterpret_cast<UInt8 *>(buffer), sizeof(buffer))) {
      if (code)
        CFRelease(code);
      why = "it is no whole bundle";
      return nullptr;
    }
    CFRelease(code);
    file = buffer;
  }
#endif
  module->_impl->code = SDL_LoadObject(file.c_str());
  if (!module->_impl->code) {
    why = SDL_GetError();
    return nullptr;
  }
  loaded[path] = module;
  return module;
}

void *PhAudioPluginModule::symbol(const char *name) const {
  return reinterpret_cast<void *>(SDL_LoadFunction(_impl->code, name));
}

const std::string &PhAudioPluginModule::path() const { return _impl->path; }

void *PhAudioPluginModule::handle() const { return _impl->code; }

void *PhAudioPluginModule::bundle() const {
#ifdef __APPLE__
  return _impl->bundle;
#else
  return nullptr;
#endif
}
