#pragma once

#include "text/PhTextStyles.hpp"

#include <QDialog>
#include <optional>
#include <vector>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

// Has somebody choose how a text is to look among the styles there are, each of
// which is shown on the text's own letters, and keep how it looks now as one
// more. Accepted with style() chosen.
class PH_EDITOR_API PhTextStylesDialog : public QDialog {
  Q_OBJECT
public:
  PhTextStylesDialog(PhTextStyles::Sample sample, PhTextStyles::Style now,
                     QWidget *parent = nullptr);

  std::optional<PhTextStyles::Style> style() const;

private:
  struct Entry {
    std::string id; // of one that was kept
    PhTextStyles::Style style;
  };
  // With the one of that id chosen; the one that is as it is now for none.
  void fill(const std::string &chosen);
  void add(const std::string &name, Entry entry);
  const Entry *current() const;
  void look();
  void save();
  void removeCurrent();

  PhTextStyles::Sample _sample;
  PhTextStyles::Style _now;
  std::vector<Entry> _entries; // by the rows of the list
  QListWidget *_list;
  QLineEdit *_name;
  QPushButton *_save;
  QPushButton *_remove;
  QPushButton *_use;
  QLabel *_note;
};