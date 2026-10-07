#include "PhAudioMixModel.hpp"
#include <PhAsset.hpp>
#include <PhAssetServer.hpp>
#include <PhAudioMixSettings.hpp>
#include <PhAudioOutputLink.hpp>
#include <PhAudioServer.hpp>
#include <PhAudioSettings.hpp>
#include <PhEngine.hpp>
#include <PhMicrophoneResource.hpp>
#include <PhSettingsServer.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <QFileInfo>
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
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

namespace {

// The microphone assets of the open project, opened so that each can say
// which channels it is.
std::vector<std::pair<const PhAsset *, std::shared_ptr<PhMicrophoneResource>>>
microphones() {
  std::vector<std::pair<const PhAsset *, std::shared_ptr<PhMicrophoneResource>>>
      found;
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("MicrophoneResource");
  if (!assets || !base)
    return found;
  for (const PhAsset *asset : assets->allAssets()) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(asset->typeName);
    if (!type || !type->isDerivedFrom(base))
      continue;
    if (auto input = std::dynamic_pointer_cast<PhMicrophoneResource>(
            assets->openAssetById(asset->id)))
      found.emplace_back(asset, std::move(input));
  }
  return found;
}

} // namespace

QVariantList PhAudioMixModel::inputs() const {
  QVariantList out;
  auto *audio = audioServer();
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!audio || !assets)
    return out;
  for (const auto &[asset, input] : microphones()) {
    const PhAudioInputInfo info = audio->getInput(asset->id);
    const std::string path = assets->pathForId(asset->id);
    QVariantMap row;
    row["id"] = QString::fromStdString(asset->id);
    row["name"] =
        !asset->originalName.empty()
            ? QString::fromStdString(asset->originalName)
            : QFileInfo(QString::fromStdString(path)).completeBaseName();
    row["channel"] = input->getChannel() + 1;
    row["channels"] = input->getChannels();
    row["wanted"] = QString::fromStdString(info.wanted);
    out.append(row);
  }
  return out;
}

void PhAudioMixModel::setInputDevice(const QString &inputId,
                                     const QString &deviceId) {
  auto *machine = PhSettingsServer::section<PhAudioSettings>();
  const std::string input = inputId.toStdString();
  if (!machine || input.empty())
    return;
  auto found = std::find_if(machine->inputs.begin(), machine->inputs.end(),
                            [&](const PhAudioInputBinding &binding) {
                              return binding.input == input;
                            });
  // Nothing said is the default device, so saying "the default" is taking
  // back what was said.
  if (deviceId.isEmpty()) {
    if (found != machine->inputs.end())
      machine->inputs.erase(found);
  } else if (found == machine->inputs.end()) {
    machine->inputs.push_back({input, deviceId.toStdString()});
  } else {
    found->device = deviceId.toStdString();
  }
  commitMachine();
  emit inputsChanged();
}

QVariantMap PhAudioMixModel::inputState(const QString &inputId) const {
  QVariantMap state;
  state["open"] = false;
  state["device"] = QString();
  state["deviceChannels"] = 0;
  state["duplex"] = false;
  if (auto *audio = audioServer()) {
    const PhAudioInputInfo info = audio->getInput(inputId.toStdString());
    state["open"] = info.open && info.listening;
    state["device"] = QString::fromStdString(info.device);
    state["deviceChannels"] = info.channels;
    state["duplex"] = info.duplex;
  }
  return state;
}

double PhAudioMixModel::inputLevel(const QString &inputId) const {
  auto *audio = audioServer();
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!audio || !assets)
    return 0.0;
  const std::string id = inputId.toStdString();
  auto input = std::dynamic_pointer_cast<PhMicrophoneResource>(
      assets->openAssetById(id));
  if (!input)
    return 0.0;
  const std::vector<float> levels = audio->getInputLevels(id);
  float peak = 0.0f;
  for (int c = input->getChannel();
       c < input->getChannel() + input->getChannels(); ++c)
    if (c >= 0 && c < static_cast<int>(levels.size()))
      peak = std::max(peak, levels[static_cast<size_t>(c)]);
  return static_cast<double>(peak);
}

QStringList PhAudioMixModel::routeOutputs() const {
  QStringList names{tr("Main")};
  if (auto *section = mix())
    for (const std::string &output : section->outputs)
      names << QString::fromStdString(output);
  return names;
}

QVariantList PhAudioMixModel::routes() const {
  QVariantList out;
  auto *section = mix();
  if (!section)
    return out;
  for (const PhAudioRoute &route : section->routes) {
    QVariantMap row;
    row["bus"] = QString::fromStdString(route.bus);
    row["output"] = QString::fromStdString(route.output);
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
  const auto wrong = [&](const QString &note) {
    state["note"] = note;
    state["ok"] = false;
    return state;
  };

  if (!route->bus.empty() && !audio->getBus(route->bus))
    return wrong(tr("no such bus"));

  // The output as it stands here: which may be nothing at all.
  int deviceChannels = 0;
  bool declared = false;
  bool open = false;
  for (const PhAudioOutputInfo &output : audio->getOutputs())
    if (output.name == route->output) {
      declared = true;
      open = output.open;
      deviceChannels = output.channels;
    }
  if (!declared)
    return wrong(tr("no such output"));
  if (!open)
    return wrong(tr("not open on this machine"));

  const int width = audio->busChannels(route->bus);
  const int last = route->channel + width; // counted from 1
  if (last > deviceChannels)
    return wrong(
        tr("to %1 — this device has %2").arg(last).arg(deviceChannels));
  if (width > 1)
    state["note"] = tr("to %1").arg(last);
  return state;
}

QVariantList PhAudioMixModel::outputs() const {
  QVariantList out;
  auto *section = mix();
  auto *audio = audioServer();
  if (!section || !audio)
    return out;

  for (const PhAudioOutputInfo &info : audio->getOutputs()) {
    std::vector<QStringList> carries(
        static_cast<size_t>(std::max(0, info.channels)));

    // The same reading of the patch the mixer makes: a route's bus on the
    // channels from where it starts, and the master mix on the main output's
    // first ones unless a route says where on it it goes.
    const auto place = [&](const std::string &bus, int channel) {
      const int width = audio->busChannels(bus);
      const QString name =
          bus.empty() ? tr("Master") : QString::fromStdString(bus);
      for (int c = 0; c < width; ++c) {
        const int target = channel + c;
        if (target < 0 || target >= info.channels)
          continue;
        carries[static_cast<size_t>(target)]
            << (width > 1 ? QStringLiteral("%1 %2").arg(name).arg(c + 1)
                          : name);
      }
    };
    bool masterRouted = false;
    for (const PhAudioRoute &route : section->routes) {
      if (route.output != info.name ||
          (!route.bus.empty() && !audio->getBus(route.bus)))
        continue;
      masterRouted = masterRouted || route.bus.empty();
      place(route.bus, route.channel);
    }
    if (info.name.empty() && !masterRouted)
      place({}, 0);

    QVariantList strips;
    for (int c = 0; c < info.channels; ++c) {
      QVariantMap strip;
      strip["channel"] = c + 1;
      strip["carries"] =
          carries[static_cast<size_t>(c)].join(QStringLiteral(" + "));
      strips.append(strip);
    }

    QVariantMap row;
    row["name"] = QString::fromStdString(info.name);
    row["label"] =
        info.name.empty() ? tr("Main") : QString::fromStdString(info.name);
    row["wanted"] = QString::fromStdString(info.wanted);
    row["device"] = QString::fromStdString(info.device);
    row["open"] = info.open;
    row["channels"] = info.channels;
    row["inputChannels"] = info.inputChannels;
    row["strips"] = strips;
    out.append(row);
  }
  return out;
}

void PhAudioMixModel::addOutput() {
  auto *section = mix();
  if (!section)
    return;
  std::string name;
  for (int n = 1;; ++n) {
    name = "Output " + std::to_string(n);
    if (std::find(section->outputs.begin(), section->outputs.end(), name) ==
        section->outputs.end())
      break;
  }
  section->outputs.push_back(std::move(name));
  commit();
  emit patchChanged();
}

void PhAudioMixModel::removeOutput(const QString &name) {
  auto *section = mix();
  const std::string output = name.toStdString();
  if (!section || output.empty())
    return;
  // Its routes go with it: a route to an output that is gone routes nothing.
  std::erase(section->outputs, output);
  std::erase_if(section->routes, [&](const PhAudioRoute &route) {
    return route.output == output;
  });
  commit();
  if (auto *machine = PhSettingsServer::section<PhAudioSettings>()) {
    std::erase_if(machine->outputs, [&](const PhAudioOutputBinding &binding) {
      return binding.output == output;
    });
    commitMachine();
  }
  emit routesChanged();
  emit patchChanged();
}

void PhAudioMixModel::renameOutput(const QString &name,
                                   const QString &renamed) {
  auto *section = mix();
  const std::string from = name.toStdString();
  const std::string to = renamed.trimmed().toStdString();
  const bool taken =
      section && std::find(section->outputs.begin(), section->outputs.end(),
                           to) != section->outputs.end();
  if (section && !from.empty() && !to.empty() && from != to && !taken) {
    for (std::string &output : section->outputs)
      if (output == from)
        output = to;
    for (PhAudioRoute &route : section->routes)
      if (route.output == from)
        route.output = to;
    // What this machine said about the output is about the same output.
    if (auto *machine = PhSettingsServer::section<PhAudioSettings>()) {
      for (PhAudioOutputBinding &binding : machine->outputs)
        if (binding.output == from)
          binding.output = to;
      commitMachine();
    }
    commit();
  }
  // Announced either way: a refused name has to leave the field.
  emit routesChanged();
  emit patchChanged();
}

void PhAudioMixModel::setOutputDevice(const QString &name,
                                      const QString &deviceId) {
  auto *machine = PhSettingsServer::section<PhAudioSettings>();
  const std::string output = name.toStdString();
  if (!machine)
    return;
  // The main output's device is the Audio section's own setting.
  if (output.empty()) {
    machine->outputDevice = deviceId.toStdString();
  } else {
    auto found = std::find_if(machine->outputs.begin(), machine->outputs.end(),
                              [&](const PhAudioOutputBinding &binding) {
                                return binding.output == output;
                              });
    if (found == machine->outputs.end())
      machine->outputs.push_back({output, deviceId.toStdString()});
    else
      found->device = deviceId.toStdString();
  }
  commitMachine();
  emit patchChanged();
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

void PhAudioMixModel::setRouteOutput(int index, int outputIndex) {
  auto *section = mix();
  PhAudioRoute *route = routeAt(index);
  if (!section || !route || outputIndex < 0 ||
      outputIndex > static_cast<int>(section->outputs.size()))
    return;
  // Row 0 is the main output, which a route names by leaving it empty.
  route->output = outputIndex == 0
                      ? std::string()
                      : section->outputs[static_cast<size_t>(outputIndex - 1)];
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

QVariantList PhAudioMixModel::outputLevels(const QString &name) const {
  QVariantList out;
  if (auto *audio = audioServer())
    for (float level : audio->getOutputLevels(name.toStdString()))
      out.append(static_cast<double>(level));
  return out;
}

void PhAudioMixModel::playTestTone(const QString &name, int channel) {
  if (auto *audio = audioServer())
    audio->playTestTone(channel - 1, 1.5, name.toStdString());
}

void PhAudioMixModel::commitMachine() {
  auto *machine = PhSettingsServer::section<PhAudioSettings>();
  if (!machine)
    return;
  machine->applied();
  // The User scope and only that one: which sound card this computer has must
  // never be written into the project.
  if (auto *settings = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
    settings->saveScope(PhSettingsScope::User);
}

void PhAudioMixModel::refresh() {
  emit busesChanged();
  emit routesChanged();
  emit patchChanged();
  emit inputsChanged();
}
