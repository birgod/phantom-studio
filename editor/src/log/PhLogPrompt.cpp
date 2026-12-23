#include "log/PhLogPrompt.hpp"

#include "PhEditor.hpp"
#include "log/PhLogPanelModel.hpp"
#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <core/PhProvided.hpp>
#include <network/PhReflectionRpc.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhVariantCast.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <QTime>
#include <QVariantMap>
#include <algorithm>
#include <exception>
#include <string>
#include <typeinfo>

namespace {

constexpr qsizetype kHistoryLimit = 200;

// Everything typed runs in the same globals, apart from those of other code run
// as a string: a name given on one line is there on the next.
PhScriptContext promptContext() {
  PhScriptContext context;
  context.setValue(PhScriptContext::ScopeName, std::string("log-prompt"));
  return context;
}

// A plugin the project stopped using may run on, its language still registered
// (PhPluginServer): it is not on offer then.
bool isOffered(const std::string &language) {
  const std::string owner = PhProvided::ownerOf("scripting", language);
  if (owner.empty())
    return true;
  const auto *server = PhEditor::engine().findSubsystem<PhPluginServer>();
  if (!server)
    return true;
  const auto &plugins = server->plugins();
  const auto plugin = std::ranges::find(plugins, owner, &PhPluginInfo::id);
  return plugin == plugins.end() || plugin->enabled;
}

// As JSON, an object by its type and id. Empty when the line had no value.
QString valueText(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return {};
  try {
    // Pixels are nothing to read.
    const PhReflectionRpc::ScopedImageSink images([](const PhImage &image) {
      return PhArchive::object(
          {{"$image", std::to_string(image.width()) + "x" +
                          std::to_string(image.height())}});
    });
    std::string text = PhReflectionRpc::toJson(value).toJson();
    if (PhVariantCast::toObject(value, typeid(PhObject)).pointer)
      text = PhVariantCast::describe(value) + " " + text;
    return QString::fromStdString(text);
  } catch (const std::exception &) {
    return QString::fromStdString(value.toString());
  }
}

QStringList linesOf(const std::string &text) {
  QString all = QString::fromStdString(text);
  all.remove(QLatin1Char('\r'));
  return all.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

} // namespace

PhLogPrompt::PhLogPrompt(PhLogPanelModel *log, QObject *parent)
    : QObject(parent), _log(log) {
  // A language comes and goes with its plugin, which is the project's.
  if (auto *plugins = PhEditor::engine().findSubsystem<PhPluginServer>())
    _pluginsConnection = plugins->changed().connect(
        [this](const PhPluginsChangedEvent &) { refreshLanguages(); });
  refreshLanguages();
}

PhLogPrompt::~PhLogPrompt() {
  if (_pluginsConnection == 0)
    return;
  if (auto *plugins = PhEditor::engine().findSubsystem<PhPluginServer>())
    plugins->changed().disconnect(_pluginsConnection);
}

void PhLogPrompt::refreshLanguages() {
  QStringList languages;
  if (const auto *scripting =
          PhEditor::engine().findSubsystem<PhScriptingServer>())
    for (const std::string &name : scripting->registeredLanguages())
      // A compiled language defines classes and runs no line.
      if (scripting->languageCaps(name).evaluate && isOffered(name))
        languages << QString::fromStdString(name);
  languages.sort();
  if (_languages == languages)
    return;

  _languages = languages;
  if (!_languages.contains(_language)) {
    _language = _languages.value(0);
    emit languageChanged();
  }
  emit languagesChanged();
}

void PhLogPrompt::setLanguage(const QString &language) {
  if (_language == language || !_languages.contains(language))
    return;
  _language = language;
  emit languageChanged();
}

void PhLogPrompt::run(const QString &code) {
  auto *scripting = PhEditor::engine().findSubsystem<PhScriptingServer>();
  if (!scripting || _language.isEmpty() || code.trimmed().isEmpty())
    return;

  if (_history.isEmpty() || _history.back() != code)
    _history << code;
  if (_history.size() > kHistoryLimit)
    _history.removeFirst();
  _historyAt = _history.size();
  _draft.clear();

  constexpr int kInfo = static_cast<int>(PhLog::Level::Info);
  constexpr int kError = static_cast<int>(PhLog::Level::Error);
  QString typed = code;
  say(kInfo, QStringLiteral(">>> ") + typed.replace("\n", "\n... "));

  const PhScriptResult result = scripting->runStringWithContext(
      code.toStdString(), _language.toStdString(), promptContext());
  for (const QString &line : linesOf(result.output))
    say(kInfo, line);
  for (const QString &line : linesOf(result.error))
    say(kError, line);
  if (!result.success)
    say(kError, QString::fromStdString(result.diagnostic));
  else if (const QString value = valueText(result.value); !value.isEmpty())
    say(kInfo, value);
}

QVariantList PhLogPrompt::complete(const QString &code, int cursor) {
  auto *scripting = PhEditor::engine().findSubsystem<PhScriptingServer>();
  if (!scripting || _language.isEmpty())
    return {};

  // A language counts in UTF-8, the prompt in UTF-16.
  const std::string text = code.toStdString();
  const int64_t at = code.left(cursor).toUtf8().size();
  const auto placeOf = [&text](int64_t bytes) {
    const auto end = static_cast<qsizetype>(
        std::clamp<int64_t>(bytes, 0, static_cast<int64_t>(text.size())));
    return static_cast<int>(QString::fromUtf8(text.data(), end).size());
  };

  QVariantList items;
  for (const PhScriptCompletion &item :
       scripting
           ->completeWithContext(text, _language.toStdString(), at,
                                 promptContext())
           .items)
    items << QVariantMap{
        {"text", QString::fromStdString(item.text)},
        {"display", QString::fromStdString(item.display)},
        {"detail", QString::fromStdString(item.detail)},
        {"kind", QString::fromStdString(item.kind)},
        {"replacementStart", placeOf(item.replacementStart)},
        {"replacementEnd", placeOf(item.replacementEnd)},
    };
  return items;
}

QString PhLogPrompt::previousHistory(const QString &draft) {
  if (_historyAt == 0)
    return draft;
  if (_historyAt == _history.size())
    _draft = draft;
  return _history[--_historyAt];
}

QString PhLogPrompt::nextHistory(const QString &draft) {
  if (_historyAt == _history.size())
    return draft;
  return ++_historyAt == _history.size() ? _draft : _history[_historyAt];
}

void PhLogPrompt::say(int level, const QString &message) {
  if (!_log)
    return;
  // Queued, as what the engine logs is (PhQtLogSink): they stay in the order
  // they were said.
  QMetaObject::invokeMethod(
      _log,
      [log = _log.data(), level, message,
       time = QTime::currentTime().toString("HH:mm:ss")] {
        log->appendTyped(level, time, message);
      },
      Qt::QueuedConnection);
}
