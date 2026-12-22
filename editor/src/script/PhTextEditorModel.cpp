#include "script/PhTextEditorModel.hpp"

#include "PhEditor.hpp"
#include "script/PhLspClient.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <os/PhFilePath.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <resource/text/PhTextResource.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <QFileInfo>
#include <QVariantMap>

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
  if (client && _lsp == client)
    return;
  if (_lsp) {
    disconnect(_lsp, nullptr, this, nullptr);
    _lsp->closeDocument(sourceFilePath());
  }
  _lsp = client;
  // The last server's.
  setDiagnostics({});
  setSemanticTokens({});
  if (!_lsp)
    return;

  connect(_lsp, &PhLspClient::diagnosticsChanged, this,
          [this](const QString &path, const QVariantList &diagnostics) {
            // The server reports on every document it knows; only ours matter.
            if (QFileInfo(path) != QFileInfo(sourceFilePath()))
              return;
            setDiagnostics(diagnostics);
          });
  connect(_lsp, &PhLspClient::semanticTokensChanged, this,
          [this](const QString &path, const PhCodeTokens &tokens) {
            if (path == sourceFilePath())
              setSemanticTokens(tokens);
          });
  connect(_lsp, &PhLspClient::ready, this, &PhTextEditorModel::openInLsp);

  // A document opened before the server was ready still has to be announced.
  if (!_assetPath.isEmpty())
    openInLsp();
}

QString PhTextEditorModel::sourceFilePath() const {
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
  if (_lsp)
    _lsp->closeDocument(sourceFilePath());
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

QString PhTextEditorModel::title() const {
  return QFileInfo(_assetPath).completeBaseName();
}

QString PhTextEditorModel::language() const {
  auto script = asScript(_resource);
  return script ? QString::fromStdString(script->language()) : QString();
}

bool PhTextEditorModel::runnable() const {
  return asScript(_resource) != nullptr;
}

QString PhTextEditorModel::text() const {
  return _resource ? QString::fromStdString(_resource->text()) : QString();
}

void PhTextEditorModel::setText(const QString &text) {
  if (!_resource || _resource->text() == text.toStdString())
    return;
  _resource->setText(text.toStdString());
  emit textChanged();
  setDirty(true);

  if (_lsp)
    _lsp->changeDocument(sourceFilePath(), text);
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
  _resource->clearDirty();
  emit textChanged();
  if (_lsp)
    _lsp->changeDocument(sourceFilePath(), text());
  setDirty(false);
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

void PhTextEditorModel::setDiagnostics(const QVariantList &diagnostics) {
  if (_diagnostics == diagnostics)
    return;
  _diagnostics = diagnostics;
  emit diagnosticsChanged();
}

void PhTextEditorModel::setSemanticTokens(const PhCodeTokens &tokens) {
  // Said even when they are the same: the view may have lost some of them to
  // edits that came out where they began.
  _semanticTokens = tokens;
  emit semanticTokensChanged();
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
