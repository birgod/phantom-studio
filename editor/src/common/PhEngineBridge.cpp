#include "common/PhEngineBridge.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <ai/PhToolCatalog.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhLog.hpp>
#include <scene/PhSceneServer.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QMetaObject>

using Json = nlohmann::json;

namespace {

Json toJson(const QVariant &value) {
  const QByteArray text =
      QJsonDocument(QJsonArray{QJsonValue::fromVariant(value)})
          .toJson(QJsonDocument::Compact);
  Json wrapped = Json::parse(text.constData(), nullptr, false);
  return wrapped.is_discarded() ? Json() : wrapped[0];
}

QVariant fromJson(const Json &value) {
  const std::string text =
      Json::array({value}).dump(-1, ' ', false, Json::error_handler_t::replace);
  return QJsonDocument::fromJson(QByteArray::fromStdString(text))
      .array()
      .at(0)
      .toVariant();
}

QVariantMap targetOf(const QVariant &target) {
  if (target.typeId() == QMetaType::QString)
    return {{"object", target}};
  return target.toMap();
}

// A tool hands images to MCP beside its JSON text ({ content: [text, image,
// ...] } with { $image: { attached: n } } where each stood). QML shows them by
// URL instead, so each goes back where it stood as a data: URL.
void putBack(Json &value, const Json &images) {
  if (value.is_object()) {
    if (auto image = value.find("$image");
        image != value.end() && image->contains("attached")) {
      const size_t index = image->value("attached", size_t(0));
      if (index >= 1 && index < images.size()) {
        const Json &block = images[index];
        (*image)["url"] = "data:" + block.value("mimeType", std::string()) +
                          ";base64," + block.value("data", std::string());
      }
      image->erase("attached");
      return;
    }
    for (auto &[key, each] : value.items())
      putBack(each, images);
  } else if (value.is_array()) {
    for (auto &each : value)
      putBack(each, images);
  }
}

Json withImagesInPlace(Json result) {
  if (!result.is_object() || !result.contains("content") ||
      !result["content"].is_array() || result["content"].empty())
    return result;
  const Json &content = result["content"];
  Json value = Json::parse(content[0].value("text", std::string("null")),
                           nullptr, false);
  if (value.is_discarded())
    return result;
  putBack(value, content);
  return value;
}

} // namespace

// The callbacks registered with the servers, and the servers they went to:
// whichever is still the engine's when this goes is told to forget them (the
// engine may have finalized first).
struct PhEngineBridge::Listening {
  PhCommandServer *commands = nullptr;
  PhSceneServer *scenes = nullptr;
  PhAssetServer *assets = nullptr;
  size_t history = 0, opened = 0, state = 0, changed = 0;
};

PhEngineBridge::PhEngineBridge(QObject *parent)
    : QObject(parent), _catalog(std::make_unique<PhToolCatalog>()),
      _listening(std::make_unique<Listening>()) {
  _catalog->installReflectionTools();
  _catalog->installCommandTools();

  auto &engine = PhEditor::engine();
  auto &l = *_listening;
  if ((l.commands = engine.findSubsystem<PhCommandServer>()))
    l.history = l.commands->addHistoryChangedCallback([this] { noteChange(); });
  if ((l.scenes = engine.findSubsystem<PhSceneServer>())) {
    l.opened = l.scenes->addOpenedCallback(
        [this](const std::string &, const std::string &) { noteChange(); });
    l.state = l.scenes->addStateCallback(
        [this](const std::string &, const std::string &, PhScene::SceneState) {
          noteChange();
        });
  }
  if ((l.assets = engine.findSubsystem<PhAssetServer>()))
    l.changed = l.assets->addChangedCallback(
        [this](const std::vector<std::string> &) { noteChange(); });
}

PhEngineBridge::~PhEngineBridge() {
  auto &engine = PhEditor::engine();
  auto &l = *_listening;
  if (l.commands && l.commands == engine.findSubsystem<PhCommandServer>())
    l.commands->removeHistoryChangedCallback(l.history);
  if (l.scenes && l.scenes == engine.findSubsystem<PhSceneServer>()) {
    l.scenes->removeOpenedCallback(l.opened);
    l.scenes->removeStateCallback(l.state);
  }
  if (l.assets && l.assets == engine.findSubsystem<PhAssetServer>())
    l.assets->removeChangedCallback(l.changed);
}

void PhEngineBridge::noteChange() {
  if (_bumpQueued.exchange(true))
    return;
  QMetaObject::invokeMethod(
      this,
      [this] {
        _bumpQueued = false;
        ++_revision;
        emit revisionChanged();
      },
      Qt::QueuedConnection);
}

void PhEngineBridge::setError(const QString &error) {
  if (_error == error)
    return;
  _error = error;
  emit errorChanged();
}

QVariant PhEngineBridge::run(const char *tool, QVariantMap args) {
  try {
    Json result = withImagesInPlace(_catalog->call(tool, toJson(args)));
    setError({});
    return fromJson(result);
  } catch (const std::exception &e) {
    const QString why = QString::fromUtf8(e.what());
    PH_LOG_WARN("editor.engine {}: {}", tool, why.toStdString());
    setError(why);
    return {};
  }
}

QVariant PhEngineBridge::get(const QVariant &target, const QString &property) {
  QVariantMap args = targetOf(target);
  args["property"] = property;
  return run("object_get", std::move(args));
}

QVariantMap PhEngineBridge::getMany(const QVariant &target,
                                    const QStringList &properties) {
  QVariantMap args = targetOf(target);
  if (!properties.isEmpty())
    args["properties"] = properties;
  return run("object_get_many", std::move(args)).toMap();
}

bool PhEngineBridge::set(const QVariant &target, const QString &property,
                         const QVariant &value) {
  QVariantMap args = targetOf(target);
  args["property"] = property;
  args["value"] = value;
  return run("object_set", std::move(args)).isValid();
}

bool PhEngineBridge::setMany(const QVariant &target,
                             const QVariantMap &values) {
  QVariantMap args = targetOf(target);
  args["values"] = values;
  return run("object_set_many", std::move(args)).isValid();
}

QVariant PhEngineBridge::call(const QVariant &target, const QString &method,
                              const QVariantList &args,
                              const QVariantMap &kwargs) {
  QVariantMap params = targetOf(target);
  params["method"] = method;
  params["args"] = args;
  params["kwargs"] = kwargs;
  return run("object_call", std::move(params));
}

QVariantMap PhEngineBridge::describe(const QVariant &target) {
  return run("object_describe", targetOf(target)).toMap();
}

bool PhEngineBridge::execute(const QString &command,
                             const QVariantMap &kwargs) {
  return run("command_execute", {{"type", command}, {"kwargs", kwargs}})
      .isValid();
}
