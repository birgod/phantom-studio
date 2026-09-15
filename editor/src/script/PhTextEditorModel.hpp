#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <memory>

class PhTextResource;
class PhLspClient;

// One open text document. Text assets and script assets share it: a script is a
// text resource that also knows a language, so the only difference the editor
// sees is whether `runnable` is true.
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

public:
  explicit PhTextEditorModel(QObject *parent = nullptr);
  ~PhTextEditorModel() override;

  // Opens the asset through the asset server. False when it is not a text
  // resource, which is the caller's cue to leave the routing alone.
  bool open(const QString &assetPath);

  // The other kind of document: a script written on an object rather than in
  // an asset (PhScriptSourceMode::Embedded). Godot calls these built-in
  // scripts, and opens them in the script editor for the same reason -- an
  // editor is a lot of behaviour to have twice.
  //
  // Held by id and read into a buffer rather than kept as a live reference: a
  // Qt panel does not own a scene object, so the text is edited here and
  // written back through the runtime when saved.
  bool openObjectScript(const QString &sceneId, const QString &objectId);
  bool isObjectScript() const { return !_objectId.isEmpty(); }
  QString objectId() const { return _objectId; }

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
  void lineRevealRequested(int line);

private:
  // The file on disk this document maps to; empty for an asset with no file,
  // which a language server cannot analyse.
  QString sourceFilePath() const;
  bool saveObjectScript();
  // Write the buffer where a language server can find it, and answer with the
  // path. Empty when there is nowhere to put it (no project).
  QString stageForLsp() const;
  void openInLsp();
  void setDirty(bool dirty);
  void setStatus(const QString &status, bool isError);

  QString _assetPath;
  std::shared_ptr<PhTextResource> _resource;
  // The embedded document: what it belongs to, and its text between saves.
  QString _sceneId;
  QString _objectId;
  QString _objectTitle;
  QString _objectLanguage;
  QString _buffer;
  // Where the embedded code is written for a language server to read. A server
  // analyses a file; this document has none, so it is given one.
  QString _stagedPath;
  bool _dirty = false;
  bool _statusIsError = false;
  QString _status;
  QVariantList _diagnostics;
  PhLspClient *_lsp = nullptr;
};
