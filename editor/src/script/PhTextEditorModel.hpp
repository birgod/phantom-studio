#pragma once

#include "script/PhCodeTokens.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>
#include <cstddef>
#include <memory>

class PhResource;
class PhLspClient;

// One open text document. Text assets and script assets share it: a script is a
// text resource that also knows a language, so the only difference the editor
// sees is whether `runnable` is true. A shader written in GLSL
// (PhGlslShaderResource) is one too; what does not compile in it is its
// diagnostics.
//
// The model owns no text of its own -- the resource is the document, and every
// edit goes straight into it. Saving means writing the resource back, either to
// its source file or, for an internally authored asset, to its .res.
class PhTextEditorModel : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString assetPath READ assetPath NOTIFY documentChanged)
  Q_PROPERTY(QString title READ title NOTIFY documentChanged)
  Q_PROPERTY(QString language READ language NOTIFY documentChanged)
  Q_PROPERTY(bool runnable READ runnable NOTIFY documentChanged)
  Q_PROPERTY(QString text READ text WRITE setText NOTIFY textChanged)
  Q_PROPERTY(bool dirty READ dirty NOTIFY dirtyChanged)
  Q_PROPERTY(QString status READ status NOTIFY statusChanged)
  Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)
  Q_PROPERTY(
      QVariantList diagnostics READ diagnostics NOTIFY diagnosticsChanged)
  Q_PROPERTY(PhCodeTokens semanticTokens READ semanticTokens NOTIFY
                 semanticTokensChanged)

public:
  explicit PhTextEditorModel(QObject *parent = nullptr);
  ~PhTextEditorModel() override;

  // Opens the asset through the asset server. False when it is nothing that is
  // text, which is the caller's cue to leave the routing alone.
  bool open(const QString &assetPath);

  QString assetPath() const { return _assetPath; }
  QString title() const;
  QString language() const;
  bool runnable() const;
  QString text() const;
  void setText(const QString &text);
  bool dirty() const { return _dirty; }
  QString status() const { return _status; }
  bool statusIsError() const { return _statusIsError; }

  Q_INVOKABLE bool save();
  // Drop in-memory edits and re-read the file. The external-edit path until
  // the file watcher lands.
  Q_INVOKABLE void reloadFromDisk();
  Q_INVOKABLE void run();
  // Cursor is a character offset; the language server wants line/character, so
  // the conversion happens here rather than in QML.
  Q_INVOKABLE QVariantList complete(const QString &text, int cursor) const;

  // Diagnostics for this document, newest wins. Each entry carries line,
  // character, severity and message.
  QVariantList diagnostics() const { return _diagnostics; }

  // What the language server says the names in the text are; empty until it
  // has, and without one.
  const PhCodeTokens &semanticTokens() const { return _semanticTokens; }

  // Moves the cursor to a 1-based line and scrolls it into view. Asked of the
  // model rather than the view because the caller (the Log panel, via the
  // window) knows the document, not the QML that shows it.
  void revealLine(int line) { emit lineRevealRequested(line); }

  // The language server this document talks to, or null when none is running.
  // Shared by every open document: one server per project, not per file.
  void setLspClient(PhLspClient *client);

signals:
  void documentChanged();
  void textChanged();
  void dirtyChanged();
  void statusChanged();
  void diagnosticsChanged();
  void semanticTokensChanged();
  void lineRevealRequested(int line);

private:
  // The file on disk this document maps to; empty for an asset with no file,
  // which a language server cannot analyse.
  QString sourceFilePath() const;
  void openInLsp();
  // The shader's own, once it is compiled again.
  void showShaderIssues();
  void setDiagnostics(const QVariantList &diagnostics);
  void setSemanticTokens(const PhCodeTokens &tokens);
  void setDirty(bool dirty);
  void setStatus(const QString &status, bool isError);

  QString _assetPath;
  std::shared_ptr<PhResource> _resource;
  size_t _statusConnection = 0; // to a shader's changes
  bool _dirty = false;
  bool _statusIsError = false;
  QString _status;
  QVariantList _diagnostics;
  PhCodeTokens _semanticTokens;
  // The window's, which goes with the language's plugin.
  QPointer<PhLspClient> _lsp;
};
