#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <memory>

class PhTextResource;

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

public:
  explicit PhTextEditorModel(QObject *parent = nullptr);
  ~PhTextEditorModel() override;

  // Opens the asset through the asset server. False when it is not a text
  // resource, which is the caller's cue to leave the routing alone.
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
  Q_INVOKABLE QVariantList complete(const QString &text, int cursor) const;

signals:
  void documentChanged();
  void textChanged();
  void dirtyChanged();
  void statusChanged();

private:
  void setDirty(bool dirty);
  void setStatus(const QString &status, bool isError);

  QString _assetPath;
  std::shared_ptr<PhTextResource> _resource;
  bool _dirty = false;
  bool _statusIsError = false;
  QString _status;
};
