#include "settings/PhOutputBindingModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <os/PhDisplay.hpp>
#include <output/PhOutputBindings.hpp>
#include <output/PhOutputServer.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/output/PhOutputResource.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QFileInfo>
#include <algorithm>

namespace {

PhOutputBindings *bindings() {
  return PhSettingsServer::section<PhOutputBindings>();
}

QString displayLabel(const PhDisplayInfo &display) {
  return QString::fromStdString(display.label) +
         QStringLiteral(" (%1×%2)").arg(display.width).arg(display.height) +
         (display.primary ? QObject::tr(" — primary") : QString());
}

// What to call a device. The asset's own name if it has one, otherwise the file
// it is: "Projector L.res" is what the person named it, and reading the id back
// would name nothing.
QString deviceName(const PhAsset &asset, const std::string &path) {
  if (!asset.originalName.empty())
    return QString::fromStdString(asset.originalName);
  return QFileInfo(QString::fromStdString(path)).completeBaseName();
}

} // namespace

PhOutputBindingModel::PhOutputBindingModel(QObject *parent) : QObject(parent) {}

PhOutputBindingModel::~PhOutputBindingModel() = default;

bool PhOutputBindingModel::projectOpen() const {
  return !PhEditor::engine().getProjectRoot().empty();
}

QVariantList PhOutputBindingModel::devices() const {
  QVariantList out;
  auto *assets = PhEditor::engine().findSubsystem<PhAssetServer>();
  auto *section = bindings();
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("OutputResource");
  if (!assets || !section || !base)
    return out;

  const std::vector<PhDisplayInfo> screens = PhDisplay::list();

  for (const PhAsset *asset : assets->allAssets()) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(asset->typeName);
    // Not an output device, or its plugin is not loaded -- in which case the
    // asset is still the project's and its binding is still kept; there is
    // simply nothing here to say about it.
    if (!type || !type->isDerivedFrom(base))
      continue;

    const std::string path = assets->pathForId(asset->id);
    // Opened, not probed with a throwaway: what screen this takes depends on
    // the screen *this* device names, so only the real one can answer.
    auto device = std::dynamic_pointer_cast<PhOutputResource>(
        assets->openAssetById(asset->id));

    const bool patched = std::any_of(
        section->bindings.begin(), section->bindings.end(),
        [&](const PhOutputBinding &b) { return b.target == asset->id; });

    // Where this actually lands right now. Resolved by the device from the
    // screen it names, so a projector that is not plugged in reports the
    // primary display -- and the page says so rather than letting it look
    // deliberate.
    const bool occupiesDisplay = device && device->occupiesDisplay();
    QString resolved;
    if (occupiesDisplay) {
      const uint32_t id = device->occupiedDisplay();
      for (const PhDisplayInfo &screen : screens)
        if ((id != 0 && screen.id == id) || (id == 0 && screen.primary))
          resolved = displayLabel(screen);
    }

    QVariantMap row;
    row["id"] = QString::fromStdString(asset->id);
    row["path"] = QString::fromStdString(path);
    row["name"] = deviceName(*asset, path);
    row["typeName"] = QString::fromStdString(asset->typeName);
    row["occupiesDisplay"] = occupiesDisplay;
    row["displayLabel"] = resolved;
    row["patched"] = patched;
    row["deviceId"] =
        QString::fromStdString(section->forTarget(asset->id).deviceId);
    out.append(row);
  }
  return out;
}

bool PhOutputBindingModel::outputEnabled() const {
  auto *section = bindings();
  return section ? section->outputEnabled : true;
}

void PhOutputBindingModel::setOutputEnabled(bool enabled) {
  auto *section = bindings();
  if (!section || section->outputEnabled == enabled)
    return;
  section->outputEnabled = enabled;
  commit();
}

void PhOutputBindingModel::setDeviceId(const QString &deviceId,
                                       const QString &value) {
  auto *section = bindings();
  if (!section || deviceId.isEmpty())
    return;
  section->recordFor(deviceId.toStdString()).deviceId = value.toStdString();
  commit();
}

void PhOutputBindingModel::clearBinding(const QString &deviceId) {
  auto *section = bindings();
  if (!section)
    return;
  section->forget(deviceId.toStdString());
  commit();
}

void PhOutputBindingModel::commit() {
  // Rebuild the live outputs before saving: an edit here is meant to be seen on
  // the wall, and the file is the record of what was seen.
  if (auto *outputs = PhEditor::engine().findSubsystem<PhOutputServer>())
    outputs->syncOutputs();
  // The User scope and only that one: this must never rewrite a committed
  // project file as a side effect.
  if (auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>())
    settings->saveScope(PhSettingsScope::User);
  emit changed();
}

void PhOutputBindingModel::refresh() { emit changed(); }
