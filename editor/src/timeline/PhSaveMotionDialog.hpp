#pragma once

#include <QDialog>
#include <QString>
#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Asks what a motion is called that is made of keys, and with `hasSides` which
// of these have the thing where it is by itself; of several things, for which
// comesTo is none, that may be another for each. Says when there is one of that
// name, which it would replace.
class PhSaveMotionDialog : public QDialog {
  Q_OBJECT
public:
  PhSaveMotionDialog(bool hasSides, std::optional<bool> comesTo,
                     QWidget *parent = nullptr);

  QString name() const;
  std::optional<bool> comesTo() const;

private:
  void look();

  QLineEdit *_name;
  QComboBox *_side;
  QLabel *_note;
  QPushButton *_save;
};
