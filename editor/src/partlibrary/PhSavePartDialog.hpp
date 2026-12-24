#pragma once

#include <QDialog>
#include <QString>
#include <string>
#include <vector>

class QLabel;
class QLineEdit;
class QPushButton;

// Asks what a part is called in the library, and says when there is one of that
// name, which it would replace.
class PhSavePartDialog : public QDialog {
  Q_OBJECT
public:
  explicit PhSavePartDialog(const QString &name, QWidget *parent = nullptr);

  QString name() const;
  QString description() const;
  std::vector<std::string> tags() const;

private:
  void look();

  QLineEdit *_name;
  QLineEdit *_description;
  QLineEdit *_tags;
  QLabel *_note;
  QPushButton *_save;
};
