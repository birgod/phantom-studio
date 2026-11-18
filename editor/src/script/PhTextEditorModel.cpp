#include "script/PhTextEditorModel.hpp"

#include "PhEditor.hpp"
#include "script/PhLspClient.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhObjectRegistry.hpp>
#include <os/PhFilePath.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <resource/text/PhTextResource.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptSource.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <PhProject.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QVariantMap>
#include <algorithm>

namespace {

PhAssetServer *assetServer() {
  return PhEditor::engine().findSubsystem<PhAssetServer>();
}

std::shared_ptr<PhScriptResource>
asScript(const std::shared_ptr<PhTextResource> &resource) {
  return std::dynamic_pointer_cast<PhScriptResource>(resource);
}

} // namespace

PhTextEditorModel::PhTextEditorModel(QObject *parent) : QObject(parent) {}

void PhTextEditorModel::setLspClient(PhLspClient *client) {
  if (_lsp == client)
    return;
  if (_lsp)
    disconnect(_lsp, nullptr, this, nullptr);
  _lsp = client;
  if (!_lsp)
    return;

  connect(_lsp, &PhLspClient::diagnosticsChanged, this,
          [this](const QString &path, const QVariantList &diagnostics) {
            // The server reports on every document it knows; only ours matter.
            if (QFileInfo(path) != QFileInfo(sourceFilePath()))
              return;
            _diagnostics = diagnostics;
            emit diagnosticsChanged();
          });

  // A document opened before the server was ready still has to be announced.
  if (!_assetPath.isEmpty())
    openInLsp();
}

QString PhTextEditorModel::sourceFilePath() const {
  // An embedded script has no file of its own, so it is given one: a language
  // server analyses a path, and without it this document would be the only one
  // in the editor with no completion and no diagnostics.
  if (isObjectScript())
    return _stagedPath;
  if (!_resource || _resource->sourcePath().empty())
    return {};
  return QString::fromStdString(
      PhFilePath::toUtf8(PhFilePath::resolve(_resource->sourcePath())));
}

void PhTextEditorModel::openInLsp() {
  const QString path = sourceFilePath();
  if (!_lsp || !_lsp->isRunning() || path.isEmpty())
    return;
  const QString languageId =
      runnable() ? language() : QStringLiteral("plaintext");
  _lsp->openDocument(path, languageId, text());
}

PhTextEditorModel::~PhTextEditorModel() {
  // The staged file belonged to this document, and nothing reads it once the
  // tab is gone. Left behind, .phantom would fill with the scripts of every
  // object anyone ever opened.
  if (_stagedPath.isEmpty())
    return;
  if (_lsp)
    _lsp->closeDocument(_stagedPath);
  QFile::remove(_stagedPath);
}

// Under .phantom, beside the rest of the project's machine-managed state: it is
// a copy for a tool to read, not something the author edits or checks in.
QString PhTextEditorModel::stageForLsp() const {
  const PhProject *project = PhEditor::engine().getProject();
  if (!project || _objectId.isEmpty())
    return {};
  const QString projectRoot = QString::fromStdString(project->getRoot());
  if (projectRoot.isEmpty())
    return {};

  QString extension;
  for (const PhScriptLanguageInfo &info : PhEditor::engine()
                                              .getSubsystem<PhScriptingServer>()
                                              .getRegisteredLanguageInfos())
    if (QString::fromStdString(info.name) == _objectLanguage)
      extension = QString::fromStdString(info.extension);
  if (extension.isEmpty())
    return {};

  const QDir dir(
      QDir(projectRoot).filePath(QStringLiteral(".phantom/embedded")));
  if (!dir.exists() && !QDir().mkpath(dir.absolutePath()))
    return {};

  const QString path = dir.filePath(_objectId + extension);
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return {};
  file.write(_buffer.toUtf8());
  return path;
}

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

  // The server only knows what it is told.
  openInLsp();
  return true;
}

bool PhTextEditorModel::openObjectScript(const QString &sceneId,
                                         const QString &objectId) {
  auto &scenes = PhEditor::engine().getSubsystem<PhSceneServer>();
  auto runtime = scenes.getRuntimeForSceneId(sceneId.toStdString());
  if (!runtime)
    return false;

  // Read on the thread that owns the object, and copy out: what the editor
  // holds afterwards is text, not a scene object.
  QString code;
  QString language;
  QString title;
  bool found = false;
  const std::string id = objectId.toStdString();
  runtime->runTaskSync([&](PhScene &) {
    PhObject *object = PhObjectRegistry::resolve(id);
    PhScriptHost *host = object ? object->scriptHost() : nullptr;
    if (!host)
      return;
    found = true;
    code = QString::fromStdString(host->scriptCode());
    language = QString::fromStdString(host->scriptLanguage());
    title = QString::fromStdString(
        object->getName().empty() ? object->getTypeName() : object->getName());
  });
  if (!found)
    return false;

  _assetPath.clear();
  _resource.reset();
  _sceneId = sceneId;
  _objectId = objectId;
  _objectTitle = title;
  _objectLanguage = language;
  _buffer = code;
  _stagedPath = stageForLsp();
  _dirty = false;
  _status.clear();
  _statusIsError = false;
  _diagnostics.clear();

  emit documentChanged();
  emit textChanged();
  emit dirtyChanged();
  emit statusChanged();
  emit diagnosticsChanged();
  return true;
}

QString PhTextEditorModel::title() const {
  // Said outright, because a built-in script has no file to name it and an
  // object's name alone would read as a document that exists somewhere.
  if (isObjectScript())
    return _objectTitle + tr(" (embedded)");
  return QFileInfo(_assetPath).completeBaseName();
}

QString PhTextEditorModel::language() const {
  if (isObjectScript())
    return _objectLanguage;
  auto script = asScript(_resource);
  return script ? QString::fromStdString(script->language()) : QString();
}

// Running means running the file, which an embedded class is not: it is a
// class the scene instantiates, and there is nothing to execute on its own.
bool PhTextEditorModel::runnable() const {
  return !isObjectScript() && asScript(_resource) != nullptr;
}

QString PhTextEditorModel::text() const {
  if (isObjectScript())
    return _buffer;
  return _resource ? QString::fromStdString(_resource->text()) : QString();
}

void PhTextEditorModel::setText(const QString &text) {
  if (isObjectScript()) {
    if (_buffer == text)
      return;
    _buffer = text;
    emit textChanged();
    setDirty(true);
    // The server reads the document from here on, not from the file; the file
    // only had to exist for it to be opened at all.
    if (_lsp)
      _lsp->changeDocument(sourceFilePath(), text);
    return;
  }

  if (!_resource || _resource->text() == text.toStdString())
    return;
  _resource->setText(text.toStdString());
  emit textChanged();
  setDirty(true);

  if (_lsp)
    _lsp->changeDocument(sourceFilePath(), text);
}

bool PhTextEditorModel::save() {
  if (isObjectScript())
    return saveObjectScript();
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

// The object is the document, so this is a save: the code goes back through the
// runtime -- on the thread that owns the object -- and the class is rebuilt
// from it. Not on every keystroke: a half-typed class does not compile, and a
// failed reload would be the only thing the author ever saw.
//
// No undo entry, for the same reason the asset path has none: this is a save of
// the text, and the editor's own undo is what steps through the text.
bool PhTextEditorModel::saveObjectScript() {
  auto &scenes = PhEditor::engine().getSubsystem<PhSceneServer>();
  auto runtime = scenes.getRuntimeForSceneId(_sceneId.toStdString());
  if (!runtime) {
    setStatus(tr("Save failed"), true);
    return false;
  }

  const std::string id = _objectId.toStdString();
  const std::string code = _buffer.toStdString();

  // Writing the code and rebuilding the class, on the thread that owns the
  // object. Answers with the diagnostic when the class did not come back.
  const auto apply = [id, code](bool &ok, std::string &diagnostic) {
    PhObject *object = PhObjectRegistry::resolve(id);
    if (!object)
      return;
    PhScriptHost &host = object->ensureScriptHost();
    host.setScriptMode(PhScriptSourceMode::Embedded);
    host.setScriptCode(code);
    ok = object->reloadScript();
    diagnostic = host.scriptDiagnostic();
  };

  // A scene with a thread of its own answers later, through the event loop. One
  // driven by the engine has already run by the time the call returns, and
  // going through a loop that may not be running would leave the save looking
  // unfinished.
  if (!runtime->isThreaded()) {
    bool ok = false;
    std::string diagnostic;
    runtime->runTaskSync([&](PhScene &) { apply(ok, diagnostic); });
    setDirty(false);
    setStatus(ok ? tr("Saved") : QString::fromStdString(diagnostic), !ok);
    return true;
  }

  QPointer<PhTextEditorModel> guard(this);
  runtime->postTask([apply, guard](PhScene &) {
    bool ok = false;
    std::string diagnostic;
    apply(ok, diagnostic);
    QMetaObject::invokeMethod(
        guard,
        [guard, ok, diagnostic] {
          if (!guard)
            return;
          guard->setDirty(false);
          guard->setStatus(
              ok ? tr("Saved") : QString::fromStdString(diagnostic), !ok);
        },
        Qt::QueuedConnection);
  });
  return true;
}

void PhTextEditorModel::reloadFromDisk() {
  if (isObjectScript())
    return; // there is no disk: the object is the document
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
  // A language server analyses the text and so knows about `self`, locals and
  // the file's own imports. The engine's completer works against a live
  // namespace instead, which is right for the console and weak for a file, so
  // it is only the fallback.
  if (_lsp && _lsp->isRunning() && !sourceFilePath().isEmpty()) {
    const int clamped = std::clamp(cursor, 0, int(text.size()));
    const QString before = text.left(clamped);
    const int line = int(before.count(QLatin1Char('\n')));
    const int lineStart = before.lastIndexOf(QLatin1Char('\n')) + 1;

    QVariantList items =
        _lsp->complete(sourceFilePath(), line, clamped - lineStart);
    if (!items.isEmpty()) {
      // The server answers with labels, not with what to replace. Without a
      // range the caller would insert at offset 0 and destroy the document, so
      // the word being typed is resolved here.
      int wordStart = clamped;
      while (wordStart > 0) {
        const QChar c = text.at(wordStart - 1);
        if (!c.isLetterOrNumber() && c != QLatin1Char('_'))
          break;
        --wordStart;
      }
      for (QVariant &entry : items) {
        QVariantMap map = entry.toMap();
        map["replacementStart"] = wordStart;
        map["replacementEnd"] = clamped;
        entry = map;
      }
      return items;
    }
  }

  QVariantList items;
  auto script = asScript(_resource);
  if (!script)
    return items;

  auto &scripting = PhEditor::engine().getSubsystem<PhScriptingServer>();

  const PhScriptCompletionResult result =
      scripting.complete(text.toStdString(), script->language(), cursor);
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
