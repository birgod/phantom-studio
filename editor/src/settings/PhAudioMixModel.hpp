#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

// QML-facing view of the project's mixes (PhAudioMixSettings): the buses beside
// the master mix.
//
// A page rather than a property grid because a bus is a row of four fields, and
// the grid draws lists of single values.
//
// Edits to a value in a row -- width, gain, whether it is heard at the desk --
// are applied and saved without re-announcing the list. Announcing it rebuilds
// every row, which takes the focus out of the field being typed in. Only what
// changes the rows themselves (adding, removing, renaming) does that.
class PhAudioMixModel : public QObject {
  Q_OBJECT

  // [{name, channels, gain, toMaster}]
  Q_PROPERTY(QVariantList buses READ buses NOTIFY busesChanged)
  Q_PROPERTY(
      double masterGain READ masterGain WRITE setMasterGain NOTIFY busesChanged)
  // How wide the master mix is right now, which is what a bus with 0 channels
  // follows. The device's to say, so shown and not edited here.
  Q_PROPERTY(int masterChannels READ masterChannels NOTIFY busesChanged)
  // False before a project is open: the buses are the project's.
  Q_PROPERTY(bool projectOpen READ projectOpen NOTIFY busesChanged)

public:
  explicit PhAudioMixModel(QObject *parent = nullptr);
  ~PhAudioMixModel() override;

  QVariantList buses() const;
  double masterGain() const;
  void setMasterGain(double gain);
  int masterChannels() const;
  bool projectOpen() const;

  // A new bus with a name nothing else has.
  Q_INVOKABLE void addBus();
  Q_INVOKABLE void removeBus(int index);
  // Refused, and the row put back, when the name is empty, the master mix's or
  // another bus's: what names a bus has to name one.
  Q_INVOKABLE void renameBus(int index, const QString &name);

  Q_INVOKABLE void setChannels(int index, int channels);
  Q_INVOKABLE void setGain(int index, double gain);
  Q_INVOKABLE void setToMaster(int index, bool toMaster);

  Q_INVOKABLE void refresh();

signals:
  void busesChanged();

private:
  // Every edit ends the same way: apply to the live mixer, persist the Project
  // scope (and only that one).
  void commit();
};
