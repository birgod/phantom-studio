#include "PhAudioMixModel.hpp"
#include <PhAudioMixSettings.hpp>
#include <PhAudioServer.hpp>
#include <PhEngine.hpp>
#include <PhSettingsServer.hpp>
#include <algorithm>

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
}

void PhAudioMixModel::removeBus(int index) {
  auto *section = mix();
  if (!section || !busAt(index))
    return;
  section->buses.erase(section->buses.begin() + index);
  commit();
  emit busesChanged();
}

void PhAudioMixModel::renameBus(int index, const QString &name) {
  auto *section = mix();
  PhAudioBusConfig *bus = busAt(index);
  if (!section || !bus)
    return;
  const std::string wanted = name.trimmed().toStdString();
  if (wanted != bus->name && !wanted.empty() &&
      !nameTaken(*section, wanted, index)) {
    bus->name = wanted;
    commit();
  }
  // Announced either way: a refused name has to leave the field.
  emit busesChanged();
}

void PhAudioMixModel::setChannels(int index, int channels) {
  PhAudioBusConfig *bus = busAt(index);
  if (!bus || bus->channels == std::max(0, channels))
    return;
  bus->channels = std::max(0, channels);
  commit();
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

void PhAudioMixModel::refresh() { emit busesChanged(); }
