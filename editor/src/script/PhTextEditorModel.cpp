#include "PhTextEditorModel.hpp"

#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhScriptResource.hpp>
#include <PhScriptingServer.hpp>
#include <PhTextResource.hpp>

#include <QFileInfo>
#include <QVariantMap>

namespace {

PhAssetServer *assetServer() {
  return PhEngine::getInstance().getSubsystem<PhAssetServer>();
}

std::shared_ptr<PhScriptResource>
asScript(const std::shared_ptr<PhTextResource> &resource) {
  return std::dynamic_pointer_cast<PhScriptResource>(resource);
}

} // namespace

PhTextEditorModel::PhTextEditorModel(QObject *parent) : QObject(parent) {}

PhTextEditorModel::~PhTextEditorModel() = default;

bool PhTextEditorModel::open(const QString &assetPath) {
  auto *assets = assetServer();
  if (!assets)
    return false;

  auto resource = std::dynamic_pointer_cast<PhTextResource>(
      assets->openAsset(assetPath.toStdString()));
  if (!resource)
    return false;

  if (!resource->isLoaded())
    resource->load();

  _assetPath = assetPath;
  _resource = std::move(resource);
  _dirty = _resource->isDirty();
  _status.clear();
  _statusIsError = false;

  emit documentChanged();
  emit textChanged();
  emit dirtyChanged();
  emit statusChanged();
  return true;
}

QString PhTextEditorModel::title() const {
  return QFileInfo(_assetPath).completeBaseName();
}

QString PhTextEditorModel::language() const {
  auto script = asScript(_resource);
  return script ? QString::fromStdString(script->language()) : QString();
}

bool PhTextEditorModel::runnable() const { return asScript(_resource) != nullptr; }

QString PhTextEditorModel::text() const {
  return _resource ? QString::fromStdString(_resource->text()) : QString();
}

void PhTextEditorModel::setText(const QString &text) {
  if (!_resource || _resource->text() == text.toStdString())
    return;
  _resource->setText(text.toStdString());
  emit textChanged();
  setDirty(true);
}

bool PhTextEditorModel::save() {
  if (!_resource)
    return false;

  // A file-backed asset writes its own file; an internally authored one lives
  // in a sibling .res that only the asset server knows how to write.
  bool saved = false;
  if (!_resource->sourcePath().empty()) {
    saved = _resource->saveSource();
  } else if (auto *assets = assetServer()) {
    saved = assets->saveInstanceAsset(_assetPath.toStdString());
    if (saved)
      _resource->clearDirty();
  }

  if (!saved) {
    setStatus(tr("Save failed"), true);
    return false;
  }

  setDirty(false);
  setStatus(tr("Saved"), false);
  return true;
}

void PhTextEditorModel::reloadFromDisk() {
  if (!_resource)
    return;
  _resource->reload();
  emit textChanged();
  setDirty(_resource->isDirty());
  setStatus(tr("Reloaded from disk"), false);
}

void PhTextEditorModel::run() {
  auto script = asScript(_resource);
  if (!script)
    return;

  const PhScriptResult result = script->run();
  QString message = QString::fromStdString(result.output);
  const auto append = [&message](const std::string &part) {
    if (part.empty())
      return;
    if (!message.isEmpty())
      message += QStringLiteral("\n");
    message += QString::fromStdString(part);
  };
  append(result.error);
  append(result.diagnostic);
  if (message.isEmpty())
    message = result.success ? tr("Ran") : tr("Failed");

  setStatus(message, !result.success);
}

QVariantList PhTextEditorModel::complete(const QString &text,
                                         int cursor) const {
  QVariantList items;
  auto script = asScript(_resource);
  if (!script)
    return items;

  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!scripting)
    return items;

  const PhScriptCompletionResult result =
      scripting->complete(text.toStdString(), script->language(), cursor);
  if (!result.success)
    return items;

  for (const PhScriptCompletion &item : result.items) {
    QVariantMap data;
    data.insert(QStringLiteral("text"), QString::fromStdString(item.text));
    data.insert(QStringLiteral("display"),
                QString::fromStdString(item.display));
    data.insert(QStringLiteral("detail"), QString::fromStdString(item.detail));
    data.insert(QStringLiteral("kind"), QString::fromStdString(item.kind));
    data.insert(QStringLiteral("replacementStart"),
                static_cast<int>(item.replacementStart));
    data.insert(QStringLiteral("replacementEnd"),
                static_cast<int>(item.replacementEnd));
    items.append(data);
  }
  return items;
}

void PhTextEditorModel::setDirty(bool dirty) {
  if (_dirty == dirty)
    return;
  _dirty = dirty;
  emit dirtyChanged();
}

void PhTextEditorModel::setStatus(const QString &status, bool isError) {
  if (_status == status && _statusIsError == isError)
    return;
  _status = status;
  _statusIsError = isError;
  emit statusChanged();
}
