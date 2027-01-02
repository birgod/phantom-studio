#pragma once

#include "common/PhEditorApi.hpp"
#include <codec/movie/PhMovieCodec.hpp>
#include <os/PhFilePath.hpp>
#include <output/PhMovieRenderServer.hpp>

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// What RenderDialog.qml shows: a movie to render of an open scene, and how the
// one asked for last goes. Exposed as `render`; the work is
// PhMovieRenderServer's.
class PH_EDITOR_API PhMovieRenderModel : public QObject {
  Q_OBJECT
  // The open scenes that have a picture, by name, and the one rendered.
  Q_PROPERTY(QStringList scenes READ scenes NOTIFY changed)
  Q_PROPERTY(int scene READ scene NOTIFY changed)
  // The other open scenes: [{name, asset, runs}].
  Q_PROPERTY(QVariantList others READ others NOTIFY changed)
  Q_PROPERTY(QStringList views READ views NOTIFY changed)
  Q_PROPERTY(int view READ view NOTIFY changed)
  // What can be written, and what is.
  Q_PROPERTY(QStringList formats READ formats NOTIFY changed)
  Q_PROPERTY(int format READ format NOTIFY changed)
  // How to have the format most ask for, where it is not among them.
  Q_PROPERTY(QString formatNote READ formatNote NOTIFY changed)
  Q_PROPERTY(QString file READ file NOTIFY changed)
  Q_PROPERTY(double start READ start NOTIFY changed)
  Q_PROPERTY(double duration READ duration NOTIFY changed)
  Q_PROPERTY(int width READ width NOTIFY changed)
  Q_PROPERTY(int height READ height NOTIFY changed)
  Q_PROPERTY(QStringList rates READ rates NOTIFY changed)
  Q_PROPERTY(int rate READ rate NOTIFY changed)
  Q_PROPERTY(int color READ color NOTIFY changed)
  // What the format carries, on this machine.
  Q_PROPERTY(QStringList colors READ colors NOTIFY changed)
  Q_PROPERTY(bool alpha READ alpha NOTIFY changed)
  Q_PROPERTY(bool takesAlpha READ takesAlpha NOTIFY changed)
  // Masks as well, where the format holds them; with depth, normals and motion
  // where the scene has them.
  Q_PROPERTY(bool passes READ passes NOTIFY changed)
  Q_PROPERTY(bool takesPasses READ takesPasses NOTIFY changed)
  Q_PROPERTY(bool hasDepth READ hasDepth NOTIFY changed)
  // How many pictures each frame is the mean of, and over how much of it.
  Q_PROPERTY(int samples READ samples NOTIFY changed)
  Q_PROPERTY(double shutterAngle READ shutterAngle NOTIFY changed)
  // What 3D cameras' pictures are drawn with, where there is another than the
  // engine; the first is that.
  Q_PROPERTY(QStringList renderers READ renderers NOTIFY changed)
  Q_PROPERTY(int renderer READ renderer NOTIFY changed)
  Q_PROPERTY(int rays READ rays NOTIFY changed)
  Q_PROPERTY(bool denoise READ denoise NOTIFY changed)
  // A file of where each thing is besides (PhMovieRenderSettings::boxes).
  Q_PROPERTY(bool boxes READ boxes NOTIFY changed)
  // The same over and over with other values (PhVariationSettings): a line for
  // each that changes, how they go together, and how many movies that is; 0 for
  // the one without any.
  Q_PROPERTY(QString variations READ variations NOTIFY changed)
  Q_PROPERTY(int variationMix READ variationMix NOTIFY changed)
  Q_PROPERTY(int variationCount READ variationCount NOTIFY changed)
  Q_PROPERTY(int variationSeed READ variationSeed NOTIFY changed)
  Q_PROPERTY(int atOnce READ atOnce NOTIFY changed)
  Q_PROPERTY(int movies READ movies NOTIFY changed)
  // Where they go, by the project.
  Q_PROPERTY(QString moviesFolder READ moviesFolder NOTIFY changed)
  // Why it cannot be rendered like this; empty when it can.
  Q_PROPERTY(QString problem READ problem NOTIFY changed)
  // {active, over, frame, frames, movie, movies, part, severity, message,
  // file}; `active`
  // while one is waited for or its result is looked at, a part of -1 before
  // the first frame.
  Q_PROPERTY(QVariantMap job READ job NOTIFY jobChanged)

public:
  explicit PhMovieRenderModel(QObject *parent = nullptr);
  ~PhMovieRenderModel() override;

  // Reads the open scenes anew, starting from this one when it has a picture.
  void prepare(const QString &sceneAsset);

  QStringList scenes() const;
  int scene() const { return _scene; }
  QVariantList others() const;
  QStringList views() const;
  int view() const { return _view; }
  QStringList formats() const;
  int format() const;
  QString formatNote() const;
  // Under the project's folder, by the project: a field shows the start of what
  // it holds, and that is where every project's files are the same.
  QString file() const {
    return QString::fromStdString(PhFilePath::shorten(_settings.file));
  }
  double start() const { return _settings.start; }
  double duration() const { return _settings.duration; }
  int width() const { return _settings.width; }
  int height() const { return _settings.height; }
  QStringList rates() const;
  int rate() const { return _rate; }
  int color() const { return static_cast<int>(_settings.color); }
  QStringList colors() const;
  bool alpha() const { return _settings.alpha; }
  bool takesAlpha() const { return takes().alpha; }
  bool passes() const { return _settings.passes; }
  bool takesPasses() const;
  bool hasDepth() const;
  int samples() const { return _settings.samples; }
  double shutterAngle() const { return _settings.shutterAngle; }
  QStringList renderers() const;
  int renderer() const;
  int rays() const { return _settings.quality.rays; }
  bool denoise() const { return _settings.quality.denoise; }
  bool boxes() const { return _settings.boxes; }
  QString variations() const;
  int variationMix() const {
    return static_cast<int>(_settings.variations.mix);
  }
  int variationCount() const { return _settings.variations.count; }
  int variationSeed() const { return _settings.variations.seed; }
  int atOnce() const { return _settings.variations.atOnce; }
  int movies() const { return _movies; }
  QString moviesFolder() const;
  QString problem() const { return _problem; }
  QVariantMap job() const;

  Q_INVOKABLE void setScene(int index);
  Q_INVOKABLE void setRuns(const QString &asset, bool runs);
  Q_INVOKABLE void setView(int index);
  Q_INVOKABLE void setFormat(int index);
  Q_INVOKABLE void setFile(const QString &file);
  Q_INVOKABLE void setStart(double seconds);
  Q_INVOKABLE void setDuration(double seconds);
  Q_INVOKABLE void setWidth(int width);
  Q_INVOKABLE void setHeight(int height);
  Q_INVOKABLE void setRate(int index);
  Q_INVOKABLE void setColor(int color);
  Q_INVOKABLE void setAlpha(bool alpha);
  Q_INVOKABLE void setPasses(bool passes);
  Q_INVOKABLE void setSamples(int samples);
  Q_INVOKABLE void setShutterAngle(double degrees);
  Q_INVOKABLE void setRenderer(int index);
  Q_INVOKABLE void setRays(int rays);
  Q_INVOKABLE void setDenoise(bool denoise);
  Q_INVOKABLE void setBoxes(bool boxes);
  Q_INVOKABLE void setVariations(const QString &lines);
  Q_INVOKABLE void setVariationMix(int mix);
  Q_INVOKABLE void setVariationCount(int count);
  Q_INVOKABLE void setVariationSeed(int seed);
  Q_INVOKABLE void setAtOnce(int count);

  // The render button; whoever has the window asks what has to be asked first
  // and then calls start().
  Q_INVOKABLE void requestStart() { emit startRequested(); }
  Q_INVOKABLE void stop();
  // Back to the settings, from a result.
  Q_INVOKABLE void dismiss();
  Q_INVOKABLE void showFile() const;
  Q_INVOKABLE void close() { emit closeRequested(); }

  // The file that would be written over; empty when there is none.
  QString fileInTheWay() const;
  void begin();

  const PhMovieRenderSettings &settings() const { return _settings; }

signals:
  void changed();
  void jobChanged();
  // The job asked for last is over.
  void finished();
  void startRequested();
  void closeRequested();

private:
  struct Scene {
    std::string asset;
    std::string id;
    bool hasPicture = false;
    double fps = 0.0; // 0 for a Scene Flow: its states' say it
    bool is3d = false;
  };
  // What a format takes beyond an opaque SDR picture.
  struct Takes {
    bool hdr = false;
    bool light = false; // and nothing else
    bool alpha = false;
  };

  Takes takes() const;
  std::vector<const Scene *> pictures() const;
  std::string extension() const;
  bool canWrite(const std::string &extension) const;
  void fitFile(const std::string &extension);
  void readScene();
  PhMovieFormat movieFormat() const;
  // After a change: what the format does not take is off, and whether it can
  // be rendered is found out.
  void settle();
  // What the lines make, and whether the open scenes have what they name.
  void readVariations();
  void readJob(uint64_t jobId);

  std::vector<Scene> _open;
  std::vector<PhMovieRenderView> _views;
  std::vector<std::string> _extensions;
  mutable std::map<std::string, Takes> _takes; // by extension
  PhMovieRenderSettings _settings;
  int _scene = -1;
  int _view = 0;
  int _rate = 0;
  bool _fileChosen = false;
  // Whose settings these are: a file chosen in one project is no place for
  // another's.
  std::filesystem::path _project;
  QString _problem;
  int _movies = 0;
  std::string _variationsProblem;
  PhMovieRenderJob _job;
  uint64_t _connection = 0;
};
