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

  // The patch: which bus goes to which channels of which output.
  // [{bus, output, channel, gain, delay}] -- the delay in milliseconds,
  // channels counted from 1, the way they are printed on the interface.
  Q_PROPERTY(QVariantList routes READ routes NOTIFY routesChanged)
  // What a route can name: "Master", then the buses; "Main", then the outputs.
  Q_PROPERTY(QStringList routeBuses READ routeBuses NOTIFY busesChanged)
  Q_PROPERTY(QStringList routeOutputs READ routeOutputs NOTIFY patchChanged)
  // Every output as it stands on this machine, the main one first:
  // [{name, label, wanted, device, open, channels, strips: [{channel,
  // carries}]}]. `name` is what the project calls it (empty for the main
  // one); `wanted` is the device id this machine was told, `device` the name
  // of the one that is open. A strip is one channel of that device and what is
  // patched to it. Changes with the patch and with the devices, so it has a
  // signal of its own.
  Q_PROPERTY(QVariantList outputs READ outputs NOTIFY patchChanged)

  // The project's inputs -- its microphone assets -- and what each is on this
  // machine: [{id, name, channel, channels, wanted}]. Which channels an input
  // is belongs to the asset and is edited in the property panel; which device
  // is this machine's and is edited here.
  Q_PROPERTY(QVariantList inputs READ inputs NOTIFY inputsChanged)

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

  QVariantList inputs() const;
  // Which device an input is on this machine. Kept with the machine. An empty
  // id is the default recording device.
  Q_INVOKABLE void setInputDevice(const QString &inputId,
                                  const QString &deviceId);
  // How loud the input is right now: the peak over the channels it is, linear.
  Q_INVOKABLE double inputLevel(const QString &inputId) const;
  // What the input's device is right now: {open, device, deviceChannels}.
  // `open` is whether it is being listened to, which it is only while
  // something in a scene uses the input. Asked for as the page shows, not
  // carried in `inputs`: it changes when a scene opens, and re-announcing the
  // rows for that would rebuild a device menu somebody has open.
  Q_INVOKABLE QVariantMap inputState(const QString &inputId) const;

  QVariantList routes() const;
  QStringList routeBuses() const;
  QStringList routeOutputs() const;
  QVariantList outputs() const;

  // A new output besides the main one, with a name nothing else has. The
  // project's; which device it is here is setOutputDevice().
  Q_INVOKABLE void addOutput();
  Q_INVOKABLE void removeOutput(const QString &name);
  // Refused, and the row put back, when the name is empty or taken. Routes to
  // it follow, and so does what this machine said about it.
  Q_INVOKABLE void renameOutput(const QString &name, const QString &renamed);
  // Which device an output is on this machine. Kept with the machine, not the
  // project. An empty id leaves the output unopened here.
  Q_INVOKABLE void setOutputDevice(const QString &name,
                                   const QString &deviceId);

  // A new route for the master mix on the first channels, to be pointed
  // somewhere.
  Q_INVOKABLE void addRoute();
  Q_INVOKABLE void removeRoute(int index);
  // `busIndex` counts into routeBuses, `outputIndex` into routeOutputs.
  Q_INVOKABLE void setRouteBus(int index, int busIndex);
  Q_INVOKABLE void setRouteOutput(int index, int outputIndex);
  // `channel` counts from 1.
  Q_INVOKABLE void setRouteChannel(int index, int channel);
  Q_INVOKABLE void setRouteGain(int index, double gain);
  Q_INVOKABLE void setRouteDelay(int index, double milliseconds);
  // Where a route ends up on this machine: {note, ok}. "– 4" for one that
  // fits, and what is wrong for one that does not (its bus is gone, or it runs
  // past the device's last output). Asked for rather than carried in `routes`
  // because it changes as a channel is typed, and re-announcing the rows then
  // would take the focus out of the field being typed in.
  Q_INVOKABLE QVariantMap routeState(int index) const;

  // Peak level of each channel of an output right now, linear. Polled by the
  // page while it is showing.
  Q_INVOKABLE QVariantList outputLevels(const QString &name) const;
  // A short tone on one channel (counted from 1) of an output, to find its
  // speaker.
  Q_INVOKABLE void playTestTone(const QString &name, int channel);

  Q_INVOKABLE void refresh();

signals:
  void busesChanged();
  void routesChanged();
  void patchChanged();
  void inputsChanged();

private:
  // Every edit ends the same way: apply to the live mixer, persist the Project
  // scope (and only that one).
  void commit();
  // The same for what is true of this machine only: which device an output is.
  void commitMachine();
};
