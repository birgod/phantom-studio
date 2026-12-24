#include "partlibrary/PhSavePartDialog.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <scene/prefab/PhPartLibrary.hpp>

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

PhSavePartDialog::PhSavePartDialog(const QString &name, QWidget *parent)
    : QDialog(parent), _name(new QLineEdit(name)), _description(new QLineEdit),
      _tags(new QLineEdit), _note(new QLabel) {
  setWindowTitle(tr("Save to Library"));
  _description->setPlaceholderText(tr("What it is for"));
  _tags->setPlaceholderText(tr("Words to find it by, with commas between"));
  _note->setWordWrap(true);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  _save = buttons->addButton(tr("Save"), QDialogButtonBox::AcceptRole);
  auto *form = new QFormLayout(this);
  form->addRow(tr("Name"), _name);
  form->addRow(tr("Description"), _description);
  form->addRow(tr("Tags"), _tags);
  form->addRow(_note);
  form->addRow(buttons);
  setMinimumWidth(440);
  connect(_name, &QLineEdit::textChanged, this, &PhSavePartDialog::look);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  _name->selectAll();
  look();
}

void PhSavePartDialog::look() {
  const bool isThere = PhEditor::engine().getSubsystem<PhPartLibrary>().hasOwn(
      _name->text().toStdString());
  _note->setText(isThere ? tr("There is a part of this name. It goes to the "
                              "trash, and this one takes its place.")
                         : tr("It can be used in every project then, with the "
                              "assets it needs."));
  _save->setText(isThere ? tr("Replace") : tr("Save"));
  _save->setEnabled(!_name->text().trimmed().isEmpty());
}

QString PhSavePartDialog::name() const { return _name->text().trimmed(); }

QString PhSavePartDialog::description() const {
  return _description->text().trimmed();
}

std::vector<std::string> PhSavePartDialog::tags() const {
  std::vector<std::string> out;
  for (const QString &tag : _tags->text().split(',', Qt::SkipEmptyParts))
    if (const QString word = tag.trimmed(); !word.isEmpty())
      out.push_back(word.toStdString());
  return out;
}
