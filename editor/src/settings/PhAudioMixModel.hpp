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

  // The patch: which bus goes to which channels of the output device.
  // [{bus, channel, gain}] -- channels counted from 1, the way they are
  // printed on the interface.
  Q_PROPERTY(QVariantList routes READ routes NOTIFY routesChanged)
  // What a route can name: "Master", then the buses.
  Q_PROPERTY(QStringList routeBuses READ routeBuses NOTIFY busesChanged)
  // One entry per channel of the output device this machine has open, saying
  // what is patched to it: [{channel, carries}]. Changes with the patch and
  // with the device, so it has a signal of its own.
  Q_PROPERTY(QVariantList outputs READ outputs NOTIFY patchChanged)
  Q_PROPERTY(QString outputName READ outputName NOTIFY patchChanged)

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

  QVariantList routes() const;
  QStringList routeBuses() const;
  QVariantList outputs() const;
  QString outputName() const;

  // A new route for the master mix on the first channels, to be pointed
  // somewhere.
  Q_INVOKABLE void addRoute();
  Q_INVOKABLE void removeRoute(int index);
  // `busIndex` counts into routeBuses.
  Q_INVOKABLE void setRouteBus(int index, int busIndex);
  // `channel` counts from 1.
  Q_INVOKABLE void setRouteChannel(int index, int channel);
  Q_INVOKABLE void setRouteGain(int index, double gain);
  // Where a route ends up on this machine: {note, ok}. "– 4" for one that
  // fits, and what is wrong for one that does not (its bus is gone, or it runs
  // past the device's last output). Asked for rather than carried in `routes`
  // because it changes as a channel is typed, and re-announcing the rows then
  // would take the focus out of the field being typed in.
  Q_INVOKABLE QVariantMap routeState(int index) const;

  // Peak level of each output device channel right now, linear. Polled by the
  // page while it is showing.
  Q_INVOKABLE QVariantList outputLevels() const;
  // A short tone on one output channel (counted from 1), to find its speaker.
  Q_INVOKABLE void playTestTone(int channel);

  Q_INVOKABLE void refresh();

signals:
  void busesChanged();
  void routesChanged();
  void patchChanged();

private:
  // Every edit ends the same way: apply to the live mixer, persist the Project
  // scope (and only that one).
  void commit();
};
