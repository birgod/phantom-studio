#pragma once

#include "common/PhEditorApi.hpp"
#include "script/PhCodeTokens.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <memory>
#include <string>
#include <vector>

// Talks to a language server so the built-in editor can offer the same
// completion and diagnostics an external editor does.
//
// We write the client, never the server: analysing Python is basedpyright's
// job, analysing C# is OmniSharp's. Adding a language means naming its server,
// not writing one -- which is the whole reason this is worth having.
//
// Everything below the LSP methods is already in the engine: PhJsonRpcPeer does
// requests, responses and the reader thread; PhLspTransport adds the one thing
// LSP has that plain JSON-RPC does not, a Content-Length header.
class PH_EDITOR_API PhLspClient : public QObject {
  Q_OBJECT

public:
  explicit PhLspClient(QObject *parent = nullptr);
  ~PhLspClient() override;

  // Start `command` for `projectRoot`, serving `language`. False when the
  // server is not installed, which is expected and not an error: the caller
  // falls back to the engine's own completion.
  //
  // Returns once the process runs, without waiting for the server to answer:
  // some take seconds to load a project, and this runs on the UI thread. It
  // serves from `ready`, or gives up with `failed`.
  //
  // A server understands one language. Handing it a document written in
  // another does not degrade gracefully -- it reports every line as a mistake,
  // which is worse than having no server at all -- so the language it serves
  // is part of what it is.
  bool start(const QString &command, const QString &projectRoot,
             const QString &language);

  // Whether it runs, or is starting, as this.
  bool isServing(const QString &command, const QString &projectRoot) const;

  // The language this server was started for; empty when it is not running.
  const QString &language() const { return _language; }
  void stop();
  bool isRunning() const;

  // Document lifecycle. The server only knows what it is told, so an editor
  // that skips these gets answers about a file that no longer exists.
  void openDocument(const QString &path, const QString &languageId,
                    const QString &text);
  void changeDocument(const QString &path, const QString &text);
  void closeDocument(const QString &path);

  // The files there are now that the project's scripts are built from. The
  // server is told of those that came, went or were written since the last
  // call: gopls does not look for itself, and without the go.mod it was not
  // told of it completes nothing.
  void setProjectFiles(const std::vector<std::string> &files);

  // Blocking completion request. Returns the same shape the editor's
  // completion popup already consumes, so the two sources are interchangeable.
  QVariantList complete(const QString &path, int line, int character);

signals:
  // The server answered and now serves. Documents opened before are not known
  // to it yet: announce them now.
  void ready();
  // The server never answered, and is stopped.
  void failed();

  // Diagnostics arrive unprompted, whenever the server has re-analysed.
  // Each entry: {line, character, endLine, endCharacter, severity, message}.
  void diagnosticsChanged(const QString &path, const QVariantList &diagnostics);
  // What the names in an open document are, for its colours. Also unprompted:
  // once it is opened, when its edits settle, and when the server has learned
  // more of the project. Never of a text edited since.
  void semanticTokensChanged(const QString &path, const PhCodeTokens &tokens);

private:
  // Asks again for the tokens of an open document, soon.
  void refreshTokens(const QString &path);
  void refreshAllTokens();
  void askForTokens();

  struct Impl;
  std::unique_ptr<Impl> _impl;
  QString _language;
};
