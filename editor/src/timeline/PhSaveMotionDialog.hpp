#pragma once

#include <QDialog>
#include <QString>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Asks what a motion is called that is made of keys, and with `hasSides` which
// of these have the thing where it is by itself; of several things, for which
// comesTo is none, that may be another for each. With `hasOutlines` it asks as
// well whether all outlines of a text go with it. Says when there is one of
// that name, which it would replace.
class PhSaveMotionDialog : public QDialog {
  Q_OBJECT
public:
  PhSaveMotionDialog(bool hasSides, std::optional<bool> comesTo,
                     bool hasOutlines, QWidget *parent = nullptr);

  QString name() const;
  std::optional<bool> comesTo() const;
  bool withOutlines() const;

private:
  void look();

  QLineEdit *_name;
  QComboBox *_side;
  QCheckBox *_outlines;
  QLabel *_note;
  QPushButton *_save;
};
