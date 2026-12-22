#include "script/PhLspClient.hpp"

#include "script/PhLspTransport.hpp"
#include <core/PhLog.hpp>
#include <network/PhJsonRpcPeer.hpp>

#include <QFileInfo>
#include <QProcess>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#include <system_error>
#include <thread>

namespace {

using Json = PhJsonRpcPeer::Json;
using namespace std::chrono_literals;

// How long a document rests before its tokens are asked for: a burst of keys
// is one question.
constexpr auto kTokensSettle = 100ms;
// Before asking again a server that was in the middle of something.
constexpr auto kTokensRetry = 1000ms;

// The document changed under the server, or it dropped the question for work
// of its own (LSP's ContentModified and ServerCancelled): worth asking again.
bool isPassing(int errorCode) {
  return errorCode == -32801 || errorCode == -32802;
}

QString pathToUri(const QString &path) {
  return QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()).toString();
}

QString uriToPath(const QString &uri) { return QUrl(uri).toLocalFile(); }

// LSP completion item kinds -> the strings the editor's popup colours by.
QString kindName(int kind) {
  switch (kind) {
  case 2:
  case 3:
    return QStringLiteral("method");
  case 5:
  case 10:
    return QStringLiteral("property");
  case 6:
    return QStringLiteral("variable");
  case 7:
  case 22:
    return QStringLiteral("type");
  case 9:
    return QStringLiteral("module");
  case 21:
    return QStringLiteral("constant");
  default:
    return QStringLiteral("symbol");
  }
}

Json semanticTokensCapability() {
  return Json::object(
      {{"requests", Json::object({{"full", true}})},
       {"formats", Json::array({"relative"})},
       {"tokenTypes",
        Json::array({"namespace", "type",     "class",         "enum",
                     "interface", "struct",   "typeParameter", "parameter",
                     "variable",  "property", "enumMember",    "event",
                     "function",  "method",   "macro",         "keyword",
                     "modifier",  "comment",  "string",        "number",
                     "regexp",    "operator", "decorator"})},
       {"tokenModifiers",
        Json::array({"declaration", "definition", "readonly", "static",
                     "deprecated", "abstract", "async", "modification",
                     "documentation", "defaultLibrary"})}});
}

} // namespace

struct PhLspClient::Impl {
  std::unique_ptr<PhJsonRpcPeer> peer;
  PhLspTransport *transport = nullptr; // owned by peer
  QString rootPath;
  bool initialized = false;
  // Documents have to carry a version that only ever increases, or a server is
  // entitled to ignore the change.
  std::map<QString, int> versions;
  QString command;
  // The project's files as the server was last told of them.
  std::map<std::string, std::filesystem::file_time_type> files;
  // Waits for the answer to `initialize`. Joined before the peer goes.
  std::jthread starting;
  // An answer queued for a start that was since stopped is not this one's.
  int generation = 0;

  // The server's names for the types and modifiers of its tokens; null when it
  // has none to give.
  Json tokenLegend;
  // The documents whose tokens are to be asked for, when the timer says.
  std::set<QString> staleTokens;
  QTimer tokenTimer;
  // Waits for one answer at a time: a server still loading the project takes
  // seconds over it. Joined before the peer goes.
  std::jthread asking;
  bool isAsking = false;
};

PhLspClient::PhLspClient(QObject *parent)
    : QObject(parent), _impl(std::make_unique<Impl>()) {
  _impl->tokenTimer.setSingleShot(true);
  connect(&_impl->tokenTimer, &QTimer::timeout, this,
          &PhLspClient::askForTokens);
}

PhLspClient::~PhLspClient() { stop(); }

bool PhLspClient::start(const QString &command, const QString &projectRoot,
                        const QString &language) {
  stop();
  if (command.trimmed().isEmpty())
    return false;

  const QStringList parts = QProcess::splitCommand(command);
  if (parts.isEmpty())
    return false;

  auto transport = std::make_unique<PhLspTransport>();
  std::vector<std::string> args;
  for (int i = 1; i < parts.size(); ++i)
    args.push_back(parts.at(i).toStdString());

  if (!transport->start(parts.first().toStdString(), args,
                        projectRoot.toStdString())) {
    // Not installed. The caller keeps whatever completion it had.
    PH_LOG_INFO("No language server at '{}'; the built-in editor falls back to "
                "the engine's own completion.",
                parts.first().toStdString());
    return false;
  }

  _impl->transport = transport.get();
  _impl->peer = std::make_unique<PhJsonRpcPeer>(std::move(transport));
  _impl->rootPath = projectRoot;
  _impl->command = command;
  // Only once it is really up: a client that is not running serves nothing.
  _language = language;

  // Diagnostics are pushed, not polled.
  _impl->peer->setNotification(
      "textDocument/publishDiagnostics", [this](const Json &params) {
        const QString path =
            uriToPath(QString::fromStdString(params.value("uri", "")));
        QVariantList out;
        for (const Json &item : params["diagnostics"].elements()) {
          const Json &start = item["range"]["start"];
          const Json &end = item["range"]["end"];
          QVariantMap entry;
          entry["line"] = start.value("line", 0);
          entry["character"] = start.value("character", 0);
          entry["endLine"] = end.value("line", 0);
          entry["endCharacter"] = end.value("character", 0);
          entry["severity"] = item.value("severity", 1);
          entry["message"] =
              QString::fromStdString(item.value("message", std::string()));
          out.append(entry);
        }
        // Queued: the reader runs on the peer's thread, the editor does not.
        QMetaObject::invokeMethod(
            this, [this, path, out]() { emit diagnosticsChanged(path, out); },
            Qt::QueuedConnection);
      });

  // The server asks the client for its settings before it will analyse
  // anything. Left unanswered it falls back to defaults, which means no
  // stubPath -- and then every engine import is unresolved and `self` has no
  // members. Empty objects are the right answer here: the real settings are in
  // the project's pyrightconfig.json, which the server reads itself.
  _impl->peer->setMethod("workspace/configuration", [](const Json &params) {
    const Json &items = params["items"];
    Json response = Json::array();
    for (size_t i = 0; i < std::max<size_t>(items.size(), 1); ++i)
      response.push(Json::object());
    return response;
  });
  _impl->peer->setMethod("client/registerCapability",
                         [](const Json &) { return Json(nullptr); });
  _impl->peer->setMethod("window/workDoneProgress/create",
                         [](const Json &) { return Json(nullptr); });

  _impl->peer->setMethod(
      "workspace/semanticTokens/refresh", [this](const Json &) {
        QMetaObject::invokeMethod(
            this, [this] { refreshAllTokens(); }, Qt::QueuedConnection);
        return Json(nullptr);
      });

  _impl->peer->start();

  const std::string rootUri = pathToUri(projectRoot).toStdString();
  Json initialize = Json::object(
      {{"processId", nullptr},
       {"rootUri", rootUri},
       // Both halves matter: the folder tells the server where the project is,
       // and the capability is what makes it ask for configuration at all.
       {"workspaceFolders",
        Json::array({Json::object({{"uri", rootUri}, {"name", "project"}})})},
       {"capabilities",
        Json::object(
            {{"workspace",
              Json::object({{"configuration", true},
                            {"workspaceFolders", true},
                            {"semanticTokens",
                             Json::object({{"refreshSupport", true}})}})},
             {"textDocument",
              Json::object(
                  {{"completion",
                    Json::object(
                        {{"completionItem",
                          Json::object({{"snippetSupport", false}})}})},
                   {"publishDiagnostics",
                    Json::object({{"relatedInformation", false}})},
                   {"semanticTokens", semanticTokensCapability()}})}})}});

  const int generation = ++_impl->generation;
  _impl->starting = std::jthread([this, generation, initialize,
                                  name = parts.first().toStdString(),
                                  peer = _impl->peer.get()](
                                     std::stop_token cancel) {
    const auto result = peer->call("initialize", initialize, 15000, cancel);
    if (cancel.stop_requested())
      return;
    QMetaObject::invokeMethod(
        this,
        [this, generation, name, ok = result.ok, error = result.errorMessage,
         tokens = result.result["capabilities"]["semanticTokensProvider"]]() {
          if (generation != _impl->generation || !_impl->peer)
            return;
          if (!ok) {
            // Not having completion is a degraded editor, not a broken one.
            const std::string output = _impl->transport->lastStrayOutput();
            PH_LOG_WARN("Language server '{}' did not initialize: {}{}", name,
                        error,
                        output.empty() ? std::string() : " (" + output + ")");
            stop();
            emit failed();
            return;
          }
          _impl->peer->notify("initialized", Json::object());
          _impl->initialized = true;
          // `full` is true, or an object of what it can do besides.
          const Json &full = tokens["full"];
          if (full.isObject() || full.asBool())
            _impl->tokenLegend = tokens["legend"];
          emit ready();
        },
        Qt::QueuedConnection);
  });
  return true;
}

void PhLspClient::stop() {
  _language.clear();
  if (_impl->starting.joinable()) {
    _impl->starting.request_stop();
    _impl->starting.join();
  }
  _impl->tokenTimer.stop();
  if (_impl->asking.joinable()) {
    _impl->asking.request_stop();
    _impl->asking.join();
  }
  _impl->isAsking = false;
  _impl->staleTokens.clear();
  _impl->tokenLegend = {};
  if (!_impl->peer)
    return;
  if (_impl->initialized) {
    // Best effort: a server that is already gone cannot answer, and that is
    // not worth reporting during teardown.
    _impl->peer->call("shutdown", Json(), 2000);
    _impl->peer->notify("exit", Json());
  }
  _impl->peer->stop();
  _impl->peer.reset();
  _impl->transport = nullptr;
  _impl->initialized = false;
  _impl->versions.clear();
  _impl->files.clear();
}

bool PhLspClient::isServing(const QString &command,
                            const QString &projectRoot) const {
  return _impl->transport && _impl->transport->isRunning() &&
         _impl->command == command && _impl->rootPath == projectRoot;
}

bool PhLspClient::isRunning() const {
  return _impl->initialized && _impl->transport &&
         _impl->transport->isRunning();
}

void PhLspClient::openDocument(const QString &path, const QString &languageId,
                               const QString &text) {
  if (!isRunning())
    return;
  _impl->versions[path] = 1;
  _impl->peer->notify(
      "textDocument/didOpen",
      Json::object({{"textDocument",
                     Json::object({{"uri", pathToUri(path).toStdString()},
                                   {"languageId", languageId.toStdString()},
                                   {"version", 1},
                                   {"text", text.toStdString()}})}}));
  refreshTokens(path);
}

void PhLspClient::changeDocument(const QString &path, const QString &text) {
  if (!isRunning() || !_impl->versions.contains(path))
    return;
  const int version = ++_impl->versions[path];
  // Full-text sync: simpler than incremental and fast enough for files of the
  // size a script asset is. Incremental only pays off on very large documents.
  _impl->peer->notify(
      "textDocument/didChange",
      Json::object(
          {{"textDocument",
            Json::object({{"uri", pathToUri(path).toStdString()},
                          {"version", version}})},
           {"contentChanges",
            Json::array({Json::object({{"text", text.toStdString()}})})}}));
  refreshTokens(path);
}

void PhLspClient::closeDocument(const QString &path) {
  if (!isRunning() || !_impl->versions.contains(path))
    return;
  _impl->versions.erase(path);
  _impl->staleTokens.erase(path);
  _impl->peer->notify(
      "textDocument/didClose",
      Json::object({{"textDocument",
                     Json::object({{"uri", pathToUri(path).toStdString()}})}}));
}

void PhLspClient::setProjectFiles(const std::vector<std::string> &files) {
  if (!isRunning())
    return;
  // LSP's FileChangeType.
  enum { Created = 1, Changed = 2, Deleted = 3 };
  Json changes = Json::array();
  const auto tell = [&](const std::string &file, int type) {
    changes.push(Json::object(
        {{"uri", pathToUri(QString::fromStdString(file)).toStdString()},
         {"type", type}}));
  };
  std::map<std::string, std::filesystem::file_time_type> now;
  for (const std::string &file : files) {
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(file, ec);
    if (ec)
      continue;
    now[file] = written;
    if (const auto told = _impl->files.find(file); told == _impl->files.end())
      tell(file, Created);
    else if (told->second != written)
      tell(file, Changed);
  }
  for (const auto &[file, written] : _impl->files)
    if (!now.contains(file))
      tell(file, Deleted);
  _impl->files = std::move(now);
  if (changes.size() == 0)
    return;
  _impl->peer->notify("workspace/didChangeWatchedFiles",
                      Json::object({{"changes", changes}}));
  // A name may be of another file, and is known now that it is there.
  refreshAllTokens();
}

void PhLspClient::refreshTokens(const QString &path) {
  if (_impl->tokenLegend.isNull())
    return;
  _impl->staleTokens.insert(path);
  _impl->tokenTimer.start(kTokensSettle);
}

void PhLspClient::refreshAllTokens() {
  for (const auto &[path, version] : _impl->versions)
    refreshTokens(path);
}

void PhLspClient::askForTokens() {
  if (!isRunning() || _impl->isAsking || _impl->staleTokens.empty())
    return;
  const QString path =
      _impl->staleTokens.extract(_impl->staleTokens.begin()).value();
  _impl->isAsking = true;
  _impl->asking =
      std::jthread([this, path, version = _impl->versions[path],
                    generation = _impl->generation, legend = _impl->tokenLegend,
                    peer = _impl->peer.get()](std::stop_token cancel) {
        const auto result = peer->call(
            "textDocument/semanticTokens/full",
            Json::object(
                {{"textDocument",
                  Json::object({{"uri", pathToUri(path).toStdString()}})}}),
            15000, cancel);
        if (cancel.stop_requested())
          return;
        // No data is a server with nothing to say yet, not a document without
        // names in it.
        const Json &data = result.result["data"];
        const bool answered = result.ok && data.isArray();
        QMetaObject::invokeMethod(
            this,
            [this, path, version, generation, answered,
             askAgain = isPassing(result.errorCode),
             tokens = answered ? PhCodeTokens::fromLsp(legend, data)
                               : PhCodeTokens()] {
              if (generation != _impl->generation || !_impl->peer)
                return;
              _impl->isAsking = false;
              // Closed or edited meanwhile: the edit has a question of its own.
              const auto now = _impl->versions.find(path);
              if (now != _impl->versions.end() && now->second == version) {
                if (answered) {
                  emit semanticTokensChanged(path, tokens);
                } else if (askAgain) {
                  _impl->staleTokens.insert(path);
                  _impl->tokenTimer.start(kTokensRetry);
                  return;
                }
              }
              // An edit still settling is asked about when it has.
              if (!_impl->tokenTimer.isActive())
                askForTokens();
            },
            Qt::QueuedConnection);
      });
}

QVariantList PhLspClient::complete(const QString &path, int line,
                                   int character) {
  QVariantList items;
  if (!isRunning())
    return items;

  const auto result = _impl->peer->call(
      "textDocument/completion",
      Json::object({{"textDocument",
                     Json::object({{"uri", pathToUri(path).toStdString()}})},
                    {"position", Json::object({{"line", line},
                                               {"character", character}})}}),
      3000);
  if (!result.ok)
    return items;

  // The reply is either a bare array or {isIncomplete, items}.
  const Json &value = result.result;
  const Json &list = value.isArray() ? value : value["items"];

  for (const Json &item : list.elements()) {
    QVariantMap entry;
    const std::string label = item.value("label", std::string());
    entry["display"] = QString::fromStdString(label);
    entry["text"] = QString::fromStdString(item.value("insertText", label));
    entry["detail"] =
        QString::fromStdString(item.value("detail", std::string()));
    entry["kind"] = kindName(item.value("kind", 0));
    // The caller replaces the word it is completing; the server's own edit
    // ranges are not used, so the popup keeps the behaviour it already has.
    entry["replacementStart"] = 0;
    entry["replacementEnd"] = 0;
    items.append(entry);
    if (items.size() >= 200)
      break; // a popup showing thousands of entries helps nobody
  }
  return items;
}
