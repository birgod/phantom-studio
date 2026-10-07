#include "PhAudioMixModel.hpp"
#include <PhAudioMixSettings.hpp>
#include <PhAudioServer.hpp>
#include <PhEngine.hpp>
#include <PhSettingsServer.hpp>
#include <algorithm>
#include <string>
#include <vector>

namespace {

PhAudioMixSettings *mix() {
  return PhSettingsServer::section<PhAudioMixSettings>();
}

PhAudioBusConfig *busAt(int index) {
  auto *section = mix();
  if (!section || index < 0 || index >= static_cast<int>(section->buses.size()))
    return nullptr;
  return &section->buses[static_cast<size_t>(index)];
}

std::string masterName() {
  auto *audio = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  return audio && audio->masterBus() ? audio->masterBus()->name()
                                     : std::string("Master");
}

PhAudioRoute *routeAt(int index) {
  auto *section = mix();
  if (!section || index < 0 ||
      index >= static_cast<int>(section->routes.size()))
    return nullptr;
  return &section->routes[static_cast<size_t>(index)];
}

PhAudioServer *audioServer() {
  return PhEngine::getInstance().getSubsystem<PhAudioServer>();
}

bool nameTaken(const PhAudioMixSettings &section, const std::string &name,
               int except = -1) {
  if (name == masterName())
    return true;
  for (size_t i = 0; i < section.buses.size(); ++i)
    if (static_cast<int>(i) != except && section.buses[i].name == name)
      return true;
  return false;
}

} // namespace

PhAudioMixModel::PhAudioMixModel(QObject *parent) : QObject(parent) {}
PhAudioMixModel::~PhAudioMixModel() = default;

bool PhAudioMixModel::projectOpen() const {
  return !PhEngine::getInstance().getProjectRoot().empty();
}

QVariantList PhAudioMixModel::buses() const {
  QVariantList out;
  auto *section = mix();
  if (!section)
    return out;
  for (const PhAudioBusConfig &bus : section->buses) {
    QVariantMap row;
    row["name"] = QString::fromStdString(bus.name);
    row["channels"] = bus.channels;
    row["gain"] = static_cast<double>(bus.gain);
    row["toMaster"] = bus.toMaster;
    out.append(row);
  }
  return out;
}

double PhAudioMixModel::masterGain() const {
  auto *section = mix();
  return section ? static_cast<double>(section->masterGain) : 1.0;
}

void PhAudioMixModel::setMasterGain(double gain) {
  auto *section = mix();
  if (!section || section->masterGain == static_cast<float>(gain))
    return;
  section->masterGain = static_cast<float>(gain);
  commit();
}

int PhAudioMixModel::masterChannels() const {
  auto *audio = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  return audio ? audio->channels() : 0;
}

void PhAudioMixModel::addBus() {
  auto *section = mix();
  if (!section)
    return;
  PhAudioBusConfig bus;
  for (int n = 1;; ++n) {
    bus.name = "Bus " + std::to_string(n);
    if (!nameTaken(*section, bus.name))
      break;
  }
  section->buses.push_back(std::move(bus));
  commit();
  emit busesChanged();
  emit patchChanged();
}

void PhAudioMixModel::removeBus(int index) {
  auto *section = mix();
  if (!section || !busAt(index))
    return;
  // A route for a bus that is gone routes nothing, so it goes with it.
  const std::string name = section->buses[static_cast<size_t>(index)].name;
  std::erase_if(section->routes,
                [&](const PhAudioRoute &route) { return route.bus == name; });
  section->buses.erase(section->buses.begin() + index);
  commit();
  emit busesChanged();
  emit routesChanged();
  emit patchChanged();
}

void PhAudioMixModel::renameBus(int index, const QString &name) {
  auto *section = mix();
  PhAudioBusConfig *bus = busAt(index);
  if (!section || !bus)
    return;
  const std::string wanted = name.trimmed().toStdString();
  if (wanted != bus->name && !wanted.empty() &&
      !nameTaken(*section, wanted, index)) {
    // The patch is in this section too, so it follows the name. What a scene
    // or an output device says is theirs to change.
    for (PhAudioRoute &route : section->routes)
      if (route.bus == bus->name)
        route.bus = wanted;
    bus->name = wanted;
    commit();
  }
  // Announced either way: a refused name has to leave the field.
  emit busesChanged();
  emit routesChanged();
  emit patchChanged();
}

void PhAudioMixModel::setChannels(int index, int channels) {
  PhAudioBusConfig *bus = busAt(index);
  if (!bus || bus->channels == std::max(0, channels))
    return;
  bus->channels = std::max(0, channels);
  commit();
  // How many device channels a route of this bus covers just changed.
  emit patchChanged();
}

void PhAudioMixModel::setGain(int index, double gain) {
  PhAudioBusConfig *bus = busAt(index);
  if (!bus || bus->gain == static_cast<float>(gain))
    return;
  bus->gain = static_cast<float>(gain);
  commit();
}

void PhAudioMixModel::setToMaster(int index, bool toMaster) {
  PhAudioBusConfig *bus = busAt(index);
  if (!bus || bus->toMaster == toMaster)
    return;
  bus->toMaster = toMaster;
  commit();
}

void PhAudioMixModel::commit() {
  auto *section = mix();
  if (!section)
    return;
  // Heard before it is written: the file is the record of what was applied.
  section->applied();
  if (auto *settings = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
    settings->saveScope(PhSettingsScope::Project);
}

QStringList PhAudioMixModel::routeBuses() const {
  QStringList names{tr("Master")};
  if (auto *section = mix())
    for (const PhAudioBusConfig &bus : section->buses)
      names << QString::fromStdString(bus.name);
  return names;
}

QVariantList PhAudioMixModel::routes() const {
  QVariantList out;
  auto *section = mix();
  auto *audio = audioServer();
  if (!section || !audio)
    return out;
  for (const PhAudioRoute &route : section->routes) {
    QVariantMap row;
    row["bus"] = QString::fromStdString(route.bus);
    row["channel"] = route.channel + 1;
    row["gain"] = static_cast<double>(route.gain);
    out.append(row);
  }
  return out;
}

QVariantMap PhAudioMixModel::routeState(int index) const {
  QVariantMap state;
  state["note"] = QString();
  state["ok"] = true;
  const PhAudioRoute *route = routeAt(index);
  auto *audio = audioServer();
  if (!route || !audio)
    return state;

  if (!route->bus.empty() && !audio->getBus(route->bus)) {
    state["note"] = tr("no such bus");
    state["ok"] = false;
    return state;
  }
  const int width = audio->busChannels(route->bus);
  const int last = route->channel + width; // counted from 1
  const int deviceChannels = audio->outputChannels();
  if (deviceChannels > 0 && last > deviceChannels) {
    state["note"] =
        tr("to %1 — this device has %2").arg(last).arg(deviceChannels);
    state["ok"] = false;
  } else if (width > 1) {
    state["note"] = tr("to %1").arg(last);
  }
  return state;
}

QVariantList PhAudioMixModel::outputs() const {
  QVariantList out;
  auto *section = mix();
  auto *audio = audioServer();
  if (!section || !audio)
    return out;
  const int deviceChannels = audio->outputChannels();
  std::vector<QStringList> carries(
      static_cast<size_t>(std::max(0, deviceChannels)));

  // The same reading of the patch the mixer makes: a route's bus on the
  // channels from where it starts, and the master mix on the first ones unless
  // a route says where it goes.
  const auto place = [&](const std::string &bus, int channel) {
    const int width = audio->busChannels(bus);
    const QString name =
        bus.empty() ? tr("Master") : QString::fromStdString(bus);
    for (int c = 0; c < width; ++c) {
      const int target = channel + c;
      if (target < 0 || target >= deviceChannels)
        continue;
      carries[static_cast<size_t>(target)]
          << (width > 1 ? QStringLiteral("%1 %2").arg(name).arg(c + 1) : name);
    }
  };
  bool masterRouted = false;
  for (const PhAudioRoute &route : section->routes) {
    if (!route.bus.empty() && !audio->getBus(route.bus))
      continue;
    masterRouted = masterRouted || route.bus.empty();
    place(route.bus, route.channel);
  }
  if (!masterRouted)
    place({}, 0);

  for (int c = 0; c < deviceChannels; ++c) {
    QVariantMap row;
    row["channel"] = c + 1;
    row["carries"] =
        carries[static_cast<size_t>(c)].join(QStringLiteral(" + "));
    out.append(row);
  }
  return out;
}

QString PhAudioMixModel::outputName() const {
  auto *audio = audioServer();
  return audio ? QString::fromStdString(audio->getOutputDeviceName())
               : QString();
}

void PhAudioMixModel::addRoute() {
  auto *section = mix();
  if (!section)
    return;
  section->routes.push_back({});
  commit();
  emit routesChanged();
  emit patchChanged();
}

void PhAudioMixModel::removeRoute(int index) {
  auto *section = mix();
  if (!section || !routeAt(index))
    return;
  section->routes.erase(section->routes.begin() + index);
  commit();
  emit routesChanged();
  emit patchChanged();
}

void PhAudioMixModel::setRouteBus(int index, int busIndex) {
  auto *section = mix();
  PhAudioRoute *route = routeAt(index);
  if (!section || !route || busIndex < 0 ||
      busIndex > static_cast<int>(section->buses.size()))
    return;
  // Row 0 is the master mix, which a route names by leaving the bus empty.
  route->bus = busIndex == 0
                   ? std::string()
                   : section->buses[static_cast<size_t>(busIndex - 1)].name;
  commit();
  emit routesChanged();
  emit patchChanged();
}

void PhAudioMixModel::setRouteChannel(int index, int channel) {
  PhAudioRoute *route = routeAt(index);
  if (!route || route->channel == channel - 1)
    return;
  route->channel = std::max(0, channel - 1);
  commit();
  emit patchChanged();
}

void PhAudioMixModel::setRouteGain(int index, double gain) {
  PhAudioRoute *route = routeAt(index);
  if (!route || route->gain == static_cast<float>(gain))
    return;
  route->gain = static_cast<float>(gain);
  commit();
}

QVariantList PhAudioMixModel::outputLevels() const {
  QVariantList out;
  if (auto *audio = audioServer())
    for (float level : audio->getOutputLevels())
      out.append(static_cast<double>(level));
  return out;
}

void PhAudioMixModel::playTestTone(int channel) {
  if (auto *audio = audioServer())
    audio->playTestTone(channel - 1);
}

void PhAudioMixModel::refresh() {
  emit busesChanged();
  emit routesChanged();
  emit patchChanged();
}
