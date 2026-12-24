#include "output/PhSiteSetup.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhAudioSettings.hpp"
#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectAffinity.hpp"
#include "core/PhObjectRegistry.hpp"
#include "network/PhHttpAccess.hpp"
#include "network/PhHttpRouter.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "network/PhReflectionRpc.hpp"
#include "output/PhOutputBindings.hpp"
#include "output/PhSitePage.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/output/PhOutputResource.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneServer.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <future>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string_view>

#include <SDL3/SDL.h>

namespace {

constexpr std::string_view kOutput = "OutputResource";
constexpr std::string_view kScreen = "WindowOutputResource";
constexpr std::string_view kWarp = "WarpLayerComponent";
constexpr std::string_view kBlend = "EdgeBlendLayerComponent";
constexpr std::string_view kSound = "sound"; // a target of its own
constexpr size_t kMostSent = 256u << 10;

const std::vector<std::string> &blendProperties() {
  static const std::vector<std::string> names = {
      "widthLeft", "widthRight", "widthTop", "widthBottom",
      "gammaLeft", "gammaRight", "gammaTop", "gammaBottom"};
  return names;
}

// What the page may change of an object of this type. `screen` is one choice
// over the two that are stored.
std::vector<std::string> settableOf(std::string_view type) {
  if (PhTypeRegistry::isDerivedFrom(type, kScreen))
    return {"screen", "screenName", "screenPort", "fullscreen", "windowSize"};
  if (PhTypeRegistry::isDerivedFrom(type, kWarp))
    return {"warp"};
  if (PhTypeRegistry::isDerivedFrom(type, kBlend))
    return blendProperties();
  return {};
}

std::string typeOf(const PhRef<PhObject> &object) {
  std::string name;
  phRunWhereOwned(object, [&] {
    if (const PhObject *live = object.get())
      if (const PhTypeInfo *type = live->typeInfo())
        name = type->name();
  });
  return name;
}

// Throws what the reflection has against it.
PhArchive get(const PhRef<PhObject> &object, const std::string &id,
              const std::vector<std::string> &properties) {
  PhArchive names = PhArchive::array();
  for (const std::string &name : properties)
    names.push(name);
  PhArchive values;
  phRunWhereOwned(object, [&] {
    values = PhReflectionRpc::getProperties(
        PhArchive::object({{"object", id}, {"properties", names}}));
  });
  return values;
}

void put(const PhRef<PhObject> &object, const std::string &id,
         const std::string &property, const PhArchive &value) {
  phRunWhereOwned(object, [&] {
    PhReflectionRpc::setProperty(PhArchive::object(
        {{"object", id}, {"property", property}, {"value", value}}));
  });
}

// Runs `work`; what went wrong when it threw.
template <typename Work> std::string complaintOf(Work &&work) {
  try {
    work();
    return {};
  } catch (const PhJsonRpcPeer::Error &e) {
    return e.message;
  } catch (const std::exception &e) {
    return e.what();
  }
}

PhArchive linesOf(const std::string &text) {
  PhArchive lines = PhArchive::array();
  for (size_t from = 0; from <= text.size();) {
    const size_t end = std::min(text.find('\n', from), text.size());
    lines.push(text.substr(from, end - from));
    from = end + 1;
  }
  return lines;
}

template <typename Settings> void keepSettings(const char *property) {
  auto *server = PhEngine::instance().findSubsystem<PhSettingsServer>();
  if (!server)
    return;
  server->notifyChanged(PhTypeRegistry::getType<Settings>(), property);
  server->saveScope(PhSettingsScope::User);
}

} // namespace

struct PhSiteSetup::Impl {
  // What a value was before it was first changed, for reset().
  std::map<std::pair<std::string, std::string>, PhArchive> shipped;
  PhSignal<PhSceneOpenedEvent>::ConnectionId opened = 0;
  PhHttpRouter::Route route = 0;
  std::string address;
  bool hearsKey = false;
  std::atomic<bool> closed = false;

  // Whether it took. An object that is not there now is another scene's.
  std::string apply(const std::string &target, const std::string &property,
                    const PhArchive &value) {
    const PhRef<PhObject> object = PhObjectRegistry::find(target);
    const auto settable = settableOf(typeOf(object));
    if (std::ranges::find(settable, property) == settable.end())
      return property + " cannot be set here";
    return complaintOf([&] {
      if (const auto key = std::pair(target, property); !shipped.contains(key))
        shipped[key] = get(object, target, {property})[property];
      put(object, target, property, value);
    });
  }

  void applyAll() {
    const auto *settings = PhSettingsServer::section<PhSiteSettings>();
    if (!settings)
      return;
    for (const PhSiteChange &change : settings->changes) {
      if (!PhObjectRegistry::find(change.target).get())
        continue;
      bool ok = false;
      const PhArchive value = PhArchive::fromJson(change.value, &ok);
      const std::string why =
          ok ? apply(change.target, change.property, value) : "not JSON";
      if (!why.empty())
        PH_LOG_WARN("PhSiteSetup: {} of {} is not as it was set here: {}",
                    change.property, change.target, why);
    }
  }

  // As it is now, for the next start.
  void keep(const std::string &target, const std::string &property) {
    auto *settings = PhSettingsServer::section<PhSiteSettings>();
    if (!settings)
      return;
    const std::string value =
        get(PhObjectRegistry::find(target), target, {property})[property]
            .toJson();
    const auto it = std::ranges::find_if(
        settings->changes, [&](const PhSiteChange &change) {
          return change.target == target && change.property == property;
        });
    if (it != settings->changes.end())
      it->value = value;
    else
      settings->changes.push_back({target, property, value});
  }

  bool isChanged(const std::string &target) const {
    const auto *settings = PhSettingsServer::section<PhSiteSettings>();
    return settings &&
           std::ranges::any_of(settings->changes, [&](const auto &change) {
             return change.target == target;
           });
  }

  void answer(PhSiteSetup &setup, const PhArchive &asked, PhArchive &reply) {
    if (const PhArchive *set = asked.find("set")) {
      const PhArchive *value = set->find("value");
      std::string why = "No value.";
      if (!value ||
          !setup.set(set->value("target", ""), set->value("property", ""),
                     *value, set->value("keep", false), why))
        reply["error"] = why;
    } else if (asked.has("reset")) {
      setup.reset(asked.value("reset", ""));
    }
    // While something is dragged only that it was taken is wanted.
    if (asked.value("describe", true))
      reply["state"] = setup.describe();
  }
};

PhSiteSetup::PhSiteSetup() : _impl(std::make_shared<Impl>()) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  if (scenes)
    // Opened, and not yet running: it never shows what it came with.
    _impl->opened = scenes->opened().connect(
        [impl = _impl.get()](const PhSceneOpenedEvent &) { impl->applyAll(); });
  _impl->applyAll();
}

namespace {

// On SDL's thread, which is the engine's.
bool onKey(void *setup, SDL_Event *event) {
  if (event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat &&
      event->key.key == SDLK_F10 && (event->key.mod & SDL_KMOD_CTRL) != 0)
    static_cast<PhSiteSetup *>(setup)->open();
  return true;
}

} // namespace

PhSiteSetup::~PhSiteSetup() {
  if (_impl->hearsKey)
    SDL_RemoveEventWatch(onKey, this);
  if (auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>())
    scenes->opened().disconnect(_impl->opened);
  // A request that waits for this thread stops waiting before it is waited for.
  _impl->closed = true;
  if (_impl->route != 0)
    PhHttpRouter::shared().remove(_impl->route);
}

PhArchive PhSiteSetup::describe() const {
  PhArchive outputs = PhArchive::array();
  PhArchive shapes = PhArchive::array();
  PhArchive blends = PhArchive::array();
  const auto *bindings = PhSettingsServer::section<PhOutputBindings>();
  std::set<std::string> seen;

  const auto addOutput = [&](const std::string &id) {
    const PhRef<PhObject> object = PhObjectRegistry::find(id);
    const std::string type = typeOf(object);
    if (!PhTypeRegistry::isDerivedFrom(type, kOutput) ||
        !seen.insert(id).second)
      return;
    const auto *resource = dynamic_cast<const PhOutputResource *>(object.get());
    PhArchive item = PhArchive::object({{"id", id},
                                        {"name", resource->name()},
                                        {"type", type},
                                        {"isChanged", _impl->isChanged(id)}});
    if (PhTypeRegistry::isDerivedFrom(type, kScreen)) {
      const PhArchive values =
          get(object, id, {"screen", "fullscreen", "windowSize"});
      for (const auto &[name, value] : values.members())
        item[name] = value;
      item["options"] = linesOf(
          PhReflectionRpc::callMethod(
              PhArchive::object({{"object", id}, {"method", "screenOptions"}}))
              .asString());
    } else {
      item["deviceId"] = bindings ? bindings->forTarget(id).deviceId : "";
    }
    outputs.push(std::move(item));
  };

  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  for (const PhSceneInfo &scene :
       scenes ? scenes->sceneInfos() : std::vector<PhSceneInfo>()) {
    const PhSceneObjectDirectory directory =
        scenes->getObjectDirectory(scene.id);
    for (const PhSceneObjectDirectoryEntry &entry : directory.objects) {
      if (entry.objectKind != PhSceneObjectKind::Component)
        continue;
      for (const PhSceneResourceReference &reference : entry.resourceReferences)
        addOutput(reference.resourceId);
      const bool isWarp = PhTypeRegistry::isDerivedFrom(entry.typeName, kWarp);
      if (!isWarp && !PhTypeRegistry::isDerivedFrom(entry.typeName, kBlend))
        continue;
      const auto *layer = directory.findObject(entry.parentId);
      PhArchive item =
          PhArchive::object({{"id", entry.id},
                             {"name", layer ? layer->name : entry.name},
                             {"scene", scene.title()},
                             {"isChanged", _impl->isChanged(entry.id)}});
      const std::string complaint = complaintOf([&] {
        const PhArchive values =
            get(PhObjectRegistry::find(entry.id), entry.id,
                isWarp ? std::vector<std::string>{"warp"} : blendProperties());
        for (const auto &[name, value] : values.members())
          item[name] = value;
        if (layer)
          item["size"] = get(PhObjectRegistry::find(layer->id), layer->id,
                             {"size"})["size"];
      });
      // Gone since the scene was listed.
      if (complaint.empty())
        (isWarp ? shapes : blends).push(std::move(item));
    }
  }

  PhArchive devices = PhArchive::array();
  if (const auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>())
    for (const PhAudioDeviceInfo &device : audio->outputDevices())
      devices.push(
          PhArchive::object({{"id", device.id}, {"name", device.name}}));
  const auto *sound = PhSettingsServer::section<PhAudioSettings>();
  return PhArchive::object(
      {{"outputs", std::move(outputs)},
       {"shapes", std::move(shapes)},
       {"blends", std::move(blends)},
       {"sound",
        PhArchive::object({{"device", sound ? sound->outputDevice : ""},
                           {"devices", std::move(devices)}})}});
}

bool PhSiteSetup::set(const std::string &target, const std::string &property,
                      const PhArchive &value, bool keep, std::string &why) {
  why.clear();
  if (target == kSound) {
    auto *sound = PhSettingsServer::section<PhAudioSettings>();
    if (!sound || property != "outputDevice" || !value.isString()) {
      why = property + " cannot be set here";
      return false;
    }
    sound->outputDevice = value.asString();
    keepSettings<PhAudioSettings>("outputDevice");
    return true;
  }
  if (property == "deviceId") {
    auto *bindings = PhSettingsServer::section<PhOutputBindings>();
    if (!bindings || !value.isString() ||
        !PhTypeRegistry::isDerivedFrom(typeOf(PhObjectRegistry::find(target)),
                                       kOutput)) {
      why = property + " cannot be set here";
      return false;
    }
    if (value.asString().empty())
      bindings->forget(target);
    else
      bindings->recordFor(target).deviceId = value.asString();
    keepSettings<PhOutputBindings>("bindings");
    return true;
  }
  // The choice is a label, which another screen may have at the next start.
  const std::vector<std::string> stored =
      property == "screen"
          ? std::vector<std::string>{"screenName", "screenPort"}
          : std::vector<std::string>{property};
  if (property == "screen")
    why = complaintOf([&] {
      const PhRef<PhObject> object = PhObjectRegistry::find(target);
      if (!PhTypeRegistry::isDerivedFrom(typeOf(object), kScreen))
        throw std::invalid_argument("screen cannot be set here");
      const PhArchive before = get(object, target, stored);
      for (const auto &[name, was] : before.members())
        _impl->shipped.try_emplace({target, name}, was);
      put(object, target, property, value);
    });
  else
    why = _impl->apply(target, property, value);
  if (!why.empty())
    return false;
  if (keep) {
    why = complaintOf([&] {
      for (const std::string &name : stored)
        _impl->keep(target, name);
    });
    keepSettings<PhSiteSettings>("changes");
  }
  return why.empty();
}

void PhSiteSetup::reset(const std::string &target) {
  const PhRef<PhObject> object = PhObjectRegistry::find(target);
  for (const auto &[key, value] : _impl->shipped)
    if (key.first == target)
      if (const std::string why =
              complaintOf([&] { put(object, target, key.second, value); });
          !why.empty())
        PH_LOG_WARN("PhSiteSetup: {} of {} stays as it is: {}", key.second,
                    target, why);
  if (auto *settings = PhSettingsServer::section<PhSiteSettings>())
    std::erase_if(settings->changes, [&](const PhSiteChange &change) {
      return change.target == target;
    });
  keepSettings<PhSiteSettings>("changes");
}

std::string PhSiteSetup::serve(std::string &why) {
  if (_impl->route != 0)
    return _impl->address;
  // No other program of this machine finds it by its port alone.
  std::string path = "/";
  std::random_device random;
  for (int i = 0; i < 4; ++i)
    path += std::format("{:08x}", random());
  const auto handle = [this, impl = _impl](const PhHttpServer::Request &request,
                                           PhHttpServer::Reply &reply) {
    if (!phIsOwnRequest(request, true)) {
      reply.set(403, "Not from here.");
      return;
    }
    if (request.method == "GET") {
      reply.set(200, phSitePageHtml(), "text/html; charset=utf-8");
      reply.headers.emplace_back("Cache-Control", "no-store");
      return;
    }
    bool ok = false;
    const PhArchive asked = PhArchive::fromJson(request.body, &ok);
    if (!ok || !asked.isObject()) {
      reply.set(400, "Not JSON.");
      return;
    }
    // Everything here is the engine's thread's.
    const auto answer = std::make_shared<std::promise<std::string>>();
    auto told = answer->get_future();
    PhEngine::instance().post([this, impl, asked, answer] {
      PhArchive said = PhArchive::object();
      if (!impl->closed) // `this` is gone when it is
        if (const std::string complaint =
                complaintOf([&] { impl->answer(*this, asked, said); });
            !complaint.empty())
          said["error"] = complaint;
      answer->set_value(said.toJson());
    });
    while (told.wait_for(std::chrono::milliseconds(50)) !=
           std::future_status::ready)
      if (impl->closed) {
        reply.set(503, "It has stopped.");
        return;
      }
    try {
      reply.set(200, told.get(), "application/json");
    } catch (const std::future_error &) { // dropped: the engine is going
      reply.set(503, "It has stopped.");
    }
  };
  auto &router = PhHttpRouter::shared();
  _impl->route = router.add(PhEndpoint(PhIpAddress::loopback(), 0), path,
                            {"GET", "POST"}, handle, why, kMostSent);
  if (_impl->route == 0)
    return {};
  _impl->address =
      std::format("http://127.0.0.1:{}{}", router.port(_impl->route), path);
  return _impl->address;
}

void PhSiteSetup::open() {
  std::string why;
  const std::string address = serve(why);
  if (address.empty()) {
    PH_LOG_ERROR("The setup page cannot be served: {}", why);
    return;
  }
  PH_LOG_INFO("The setup page is at {}", address);
  if (!SDL_OpenURL(address.c_str()))
    PH_LOG_WARN("No browser opened for it ({}): open {} on this machine",
                SDL_GetError(), address);
}

void PhSiteSetup::listenForKey() {
  if (!_impl->hearsKey)
    _impl->hearsKey = SDL_AddEventWatch(onKey, this);
}

PH_REGISTRATION {
  PhType<PhSiteChange>("SiteChange")
      .module("Output")
      .constructor<>()
      .property("target", &PhSiteChange::target)
      .property("property", &PhSiteChange::property)
      .property("value", &PhSiteChange::value);

  PhType<PhSiteSettings>("SiteSettings")
      .module("Output")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Output")
      .typeMeta(PhMeta::EditorVisible, false)
      .property("changes", &PhSiteSettings::changes)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "What an exported show has otherwise on this machine than it "
            "came with: screens, projector shapes and edge blends, set on its "
            "setup page.");
}
