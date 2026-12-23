#pragma once

#include <QDialog>
#include <functional>

class PhMovieRenderModel;

// File > Render…: a movie of an open scene, drawn in the background
// (PhMovieRenderServer). It may be closed meanwhile, and comes back to say how
// that ended.
class PhMovieRenderDialog : public QDialog {
  Q_OBJECT

public:
  // `settled` is asked before a render, which reads the project's files:
  // whether what is not saved was dealt with. False: not now.
  PhMovieRenderDialog(QWidget *parent, std::function<bool()> settled);

  // In front, on this scene when it has a picture. One that goes on is shown
  // instead of the settings.
  void present(const QString &sceneAsset);

private:
  void start();

  std::function<bool()> _settled;
  PhMovieRenderModel *_model = nullptr;
};
