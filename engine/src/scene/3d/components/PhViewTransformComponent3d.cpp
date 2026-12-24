#include "scene/3d/components/PhViewTransformComponent3d.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhColorTransformProvider.hpp"
#include "render/PhPostEffects.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneNode.hpp"

#include <exception>
#include <format>
#include <mutex>
#include <optional>
#include <utility>

namespace {

// Everything a baked table depends on.
struct Wanted {
  std::string named;    // the provider asked for; empty for the default
  std::string provider; // the one that is, by its own name; empty for none
  uint64_t revision = 0;
  PhViewTransformRequest request;

  bool operator==(const Wanted &) const = default;
};

struct Made {
  std::shared_ptr<const PhColorLutTable> table; // null when it failed
  PhColorSpace output;
  PhDiagnostic status;
};

// What the loading thread works on. Shared with it: the component may be gone
// before the table is made.
struct Bakery {
  std::mutex mutex;
  std::optional<Wanted> wanted;
  bool running = false;
  bool undrawn = false; // made, and no picture drawn with it yet
  Made made;
};

PhProviderServer *providerServer() {
  return PhEngine::instance().findSubsystem<PhProviderServer>();
}

Made bake(const Wanted &wanted) {
  try {
    auto *providers = providerServer();
    const auto provider =
        providers ? providers->lease<PhColorTransformProvider>(wanted.provider)
                  : PhProviderServer::Lease<PhColorTransformProvider>();
    if (!provider)
      return {.status = PhDiagnostic::error(
                  std::format("{} is gone.", wanted.provider))};
    PhBakedViewTransform baked;
    std::string error;
    if (!provider->bakeView(wanted.request, baked, error))
      return {.status = PhDiagnostic::error(std::move(error))};
    auto table = PhColorLutTable::make(std::move(baked.lut));
    // Up to the GPU from here rather than from the draw that first needs it.
    table->useTexture();
    return {.table = std::move(table),
            .output = baked.output,
            .status = PhDiagnostic::ok(
                std::format("{} on {}", baked.view, baked.display))};
  } catch (const std::exception &e) {
    return {.status = PhDiagnostic::error(e.what())};
  }
}

// The newest wanted, again until nothing newer was asked for meanwhile.
void bakeWanted(const std::shared_ptr<Bakery> &bakery) {
  std::unique_lock lock(bakery->mutex);
  while (bakery->wanted && !bakery->wanted->provider.empty()) {
    const Wanted wanted = *bakery->wanted;
    lock.unlock();
    Made made = bake(wanted);
    lock.lock();
    if (bakery->wanted != wanted)
      continue;
    bakery->made = std::move(made);
    bakery->undrawn = true;
    break;
  }
  bakery->running = false;
}

std::string optionsOf(const std::string &empty,
                      const std::vector<std::string> &names) {
  // One a line, the empty name first with what it means.
  std::string options = "\t" + empty;
  for (const auto &name : names)
    options += "\n" + name;
  return options;
}

} // namespace

struct PhViewTransformComponent3d::Impl {
  // The views are drawn on the render thread, which reads the names.
  mutable std::mutex mutex;
  std::string provider;
  std::string display;
  std::string view;
  std::string look;
  std::shared_ptr<Bakery> bakery = std::make_shared<Bakery>();
  PhStatus status;

  std::string get(const std::string Impl::*name) const {
    const std::lock_guard lock(mutex);
    return this->*name;
  }
  bool set(std::string Impl::*name, const std::string &value) {
    const std::lock_guard lock(mutex);
    if (this->*name == value)
      return false;
    this->*name = value;
    return true;
  }

  PhProviderServer::Lease<PhColorTransformProvider> lease() const {
    auto *providers = providerServer();
    if (!providers)
      return {};
    return providers->lease<PhColorTransformProvider>(get(&Impl::provider));
  }

  // Starts on a table when what is wanted is not what there is.
  void refresh(const PhScene *scene) const {
    Wanted wanted;
    if (const auto from = lease()) {
      wanted.provider = from->name();
      wanted.revision = from->revision();
    }
    {
      const std::lock_guard lock(mutex);
      wanted.named = provider;
      wanted.request.display = display;
      wanted.request.view = view;
      wanted.request.look = look;
    }
    wanted.request.hdr = scene && scene->colorMode() == PhSceneColorMode::Hdr;
    {
      const std::lock_guard lock(bakery->mutex);
      if (bakery->wanted == wanted)
        return;
      bakery->wanted = wanted;
      if (wanted.provider.empty()) {
        bakery->made = {
            .status = PhDiagnostic::error(
                wanted.named.empty()
                    ? std::string("Nothing here manages colour. "
                                  "Turn on the OpenColorIO plugin.")
                    : std::format("There is no {} to manage colour.",
                                  wanted.named))};
        bakery->undrawn = true;
        return;
      }
      if (bakery->running)
        return;
      bakery->running = true;
    }
    auto work = [bakery = bakery] { bakeWanted(bakery); };
    if (auto *resources =
            PhEngine::instance().findSubsystem<PhResourceServer>())
      resources->runInBackground(std::move(work));
    else
      work();
  }
};

PhViewTransformComponent3d::PhViewTransformComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhViewTransformComponent3d::~PhViewTransformComponent3d() = default;

std::string PhViewTransformComponent3d::provider() const {
  return _impl->get(&Impl::provider);
}
void PhViewTransformComponent3d::setProvider(const std::string &name) {
  if (_impl->set(&Impl::provider, name))
    notifyPropertyChanged("provider");
}

std::string PhViewTransformComponent3d::display() const {
  return _impl->get(&Impl::display);
}
void PhViewTransformComponent3d::setDisplay(const std::string &display) {
  if (_impl->set(&Impl::display, display))
    notifyPropertyChanged("display");
}

std::string PhViewTransformComponent3d::view() const {
  return _impl->get(&Impl::view);
}
void PhViewTransformComponent3d::setView(const std::string &view) {
  if (_impl->set(&Impl::view, view))
    notifyPropertyChanged("view");
}

std::string PhViewTransformComponent3d::look() const {
  return _impl->get(&Impl::look);
}
void PhViewTransformComponent3d::setLook(const std::string &look) {
  if (_impl->set(&Impl::look, look))
    notifyPropertyChanged("look");
}

std::string PhViewTransformComponent3d::providerOptions() const {
  auto *providers = providerServer();
  return optionsOf("Default", providers ? providers->getNames(std::string(
                                              PhColorTransformProvider::kKind))
                                        : std::vector<std::string>());
}

std::string PhViewTransformComponent3d::displayOptions() const {
  const auto from = _impl->lease();
  return optionsOf("Automatic",
                   from ? from->displays() : std::vector<std::string>());
}

std::string PhViewTransformComponent3d::viewOptions() const {
  const PhSceneNode *node = ownerNode();
  const PhScene *scene = node ? node->scene() : nullptr;
  const auto from = _impl->lease();
  return optionsOf(
      "Automatic",
      from ? from->views(display(),
                         scene && scene->colorMode() == PhSceneColorMode::Hdr)
           : std::vector<std::string>());
}

std::string PhViewTransformComponent3d::lookOptions() const {
  const auto from = _impl->lease();
  return optionsOf("The view's own",
                   from ? from->looks() : std::vector<std::string>());
}

PhDiagnostic PhViewTransformComponent3d::status() const {
  return _impl->status.get();
}

void PhViewTransformComponent3d::addTo(PhPostEffects &effects) const {
  if (effects.viewTransform)
    return;
  const PhSceneNode *node = ownerNode();
  _impl->refresh(node ? node->scene() : nullptr);
  const std::lock_guard lock(_impl->bakery->mutex);
  _impl->bakery->undrawn = false;
  effects.viewTransform = PhViewTransformSettings{
      .table = _impl->bakery->made.table,
      .output = _impl->bakery->made.output,
  };
}

bool PhViewTransformComponent3d::hasLiveContent() const {
  const std::lock_guard lock(_impl->bakery->mutex);
  return _impl->bakery->running || _impl->bakery->undrawn;
}

void PhViewTransformComponent3d::onUpdateContent() {
  PhPostEffect3d::onUpdateContent();
  const PhSceneNode *node = ownerNode();
  _impl->refresh(node ? node->scene() : nullptr);
  PhDiagnostic status;
  {
    const std::lock_guard lock(_impl->bakery->mutex);
    // While the next table is made the last one's stands: it draws.
    status = _impl->bakery->made.status;
    if (status.message.empty())
      status = PhDiagnostic::info("Preparing the view.");
  }
  _impl->status.report(std::move(status));
}

void PhViewTransformComponent3d::onUnload() {
  {
    const std::lock_guard lock(_impl->bakery->mutex);
    _impl->bakery->wanted.reset();
    _impl->bakery->made = {};
    _impl->bakery->undrawn = false;
  }
  PhPostEffect3d::onUnload();
}

PH_REGISTRATION {
  PhType<PhViewTransformComponent3d>("ViewTransformComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "View Transform")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Shows the scene through a colour configuration's view, ACES "
                "for one, in place of the environment's tone mapping. Needs a "
                "plugin that manages colour (OpenColorIO). The first one in "
                "the scene is used.")
      .property("provider", &PhViewTransformComponent3d::provider,
                &PhViewTransformComponent3d::setProvider)
      .meta(PhMeta::ProviderKind, "color")
      .meta(PhMeta::OptionsMethod, "providerOptions")
      .meta(PhMeta::Description,
            "Whose configuration, by name "
            "(ProviderServer.getNames(\"color\")); empty is the default one.")
      .property("display", &PhViewTransformComponent3d::display,
                &PhViewTransformComponent3d::setDisplay)
      .meta(PhMeta::OptionsMethod, "displayOptions")
      .meta(PhMeta::Description,
            "The display the picture is made for. Empty is one for what the "
            "scene draws in, SDR or HDR.")
      .property("view", &PhViewTransformComponent3d::view,
                &PhViewTransformComponent3d::setView)
      .meta(PhMeta::OptionsMethod, "viewOptions")
      .meta(PhMeta::Description,
            "How the scene is shown on it, by one of the display's views. "
            "Empty is the display's first.")
      .property("look", &PhViewTransformComponent3d::look,
                &PhViewTransformComponent3d::setLook)
      .meta(PhMeta::OptionsMethod, "lookOptions")
      .meta(PhMeta::Description,
            "A look of the configuration's, applied before the view.")
      .method("providerOptions", &PhViewTransformComponent3d::providerOptions)
      .method("displayOptions", &PhViewTransformComponent3d::displayOptions)
      .method("viewOptions", &PhViewTransformComponent3d::viewOptions)
      .method("lookOptions", &PhViewTransformComponent3d::lookOptions)
      .readOnlyProperty("status", &PhViewTransformComponent3d::status)
      .meta(PhMeta::Transient);
}
