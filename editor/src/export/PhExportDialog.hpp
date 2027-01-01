#pragma once

#include "common/PhEditorApi.hpp"

#include <QDialog>
#include <functional>

class PhExportModel;

// File > Export Project…: what the project is exported as and where to. Asks
// only; whoever opened it does the export.
class PH_EDITOR_API PhExportDialog : public QDialog {
  Q_OBJECT

public:
  // `start` is called with the folder once everything is chosen; false leaves
  // the dialog open.
  PhExportDialog(QWidget *parent, std::function<bool(const QString &)> start);

  // In front, for the project open now; `startFolder` is where exports go
  // while none was chosen, and `activeScene` the one that is worked on
  // (PhExportModel::prepare).
  void present(const QString &startFolder, const QString &activeScene = {});

private:
  std::function<bool(const QString &)> _start;
  PhExportModel *_model = nullptr;
};
