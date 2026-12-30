#pragma once

#include "common/PhEditorApi.hpp"

#include <QDialog>
#include <QString>
#include <QStringList>
#include <utility>
#include <vector>

class QComboBox;
class QPushButton;

// Asks which object each layer of a motion of several goes on. An object is for
// one of them: chosen for another, it changes places with what that had.
class PH_EDITOR_API PhMotionLayersDialog : public QDialog {
  Q_OBJECT
public:
  struct Layer {
    QString name; // what it is called in the motion
    QString what; // and what it moves
    QString on;   // the object it is on at first, "" for none
    std::vector<std::pair<QString, QString>> choices; // ids and names
  };
  PhMotionLayersDialog(const QString &motion, const std::vector<Layer> &layers,
                       QWidget *parent = nullptr);

  // For each of the layers, "" for none.
  QStringList objectIds() const;

private:
  void choose(size_t row);

  std::vector<QComboBox *> _rows;
  QStringList _were; // before the choice that is being made
  QPushButton *_put;
};
