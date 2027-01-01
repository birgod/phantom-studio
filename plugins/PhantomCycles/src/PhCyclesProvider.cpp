#include "PhCyclesProvider.hpp"

#include "PhCyclesRenderer.hpp"

#include <utility>

#include <dlfcn.h>

namespace {
namespace fs = std::filesystem;

int ofThisModule;

fs::path besideThis() {
  Dl_info info{};
  if (!dladdr(&ofThisModule, &info) || !info.dli_fname)
    return {};
  return fs::path(info.dli_fname).parent_path() / "cycles";
}
} // namespace

PhCyclesProvider::PhCyclesProvider(fs::path kernels, bool onProcessor)
    : _kernels(std::move(kernels)), _onProcessor(onProcessor) {}

std::unique_ptr<PhShotRenderer> PhCyclesProvider::create(std::string &error) {
  const fs::path kernels = _kernels.empty() ? besideThis() : _kernels;
  std::error_code ignored;
  if (!fs::is_directory(kernels / "source", ignored)) {
    error = "its kernels are not in " + kernels.string();
    return nullptr;
  }
  auto renderer = std::make_unique<PhCyclesRenderer>(kernels);
  if (!renderer->open(_onProcessor, error))
    return nullptr;
  return renderer;
}
