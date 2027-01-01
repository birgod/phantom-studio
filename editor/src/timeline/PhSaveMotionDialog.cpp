#include "timeline/PhSaveMotionDialog.hpp"

#include "timeline/PhOwnMotions.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

PhSaveMotionDialog::PhSaveMotionDialog(bool hasSides,
                                       std::optional<bool> comesTo,
                                       bool hasOutlines, QWidget *parent)
    : QDialog(parent), _name(new QLineEdit), _side(new QComboBox),
      _outlines(new QCheckBox(
          tr("With the outlines, shadows and extrusions of the text"))),
      _note(new QLabel) {
  setWindowTitle(tr("Save as Motion"));
  _name->setPlaceholderText(tr("What it is called in the Motion menu"));
  if (!comesTo)
    _side->addItem(tr("As is likely for each object"));
  _side->addItem(tr("Ends where the object is"), true);
  _side->addItem(tr("Starts where the object is"), false);
  _side->setCurrentIndex(comesTo.value_or(true) ? 0 : 1);
  _note->setWordWrap(true);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  _save = buttons->addButton(tr("Save"), QDialogButtonBox::AcceptRole);
  auto *form = new QFormLayout(this);
  form->addRow(tr("Name"), _name);
  form->addRow(tr("Motion"), _side);
  form->setRowVisible(_side, hasSides);
  form->addRow(tr("Look"), _outlines);
  form->setRowVisible(_outlines, hasOutlines);
  _outlines->setToolTip(tr("A text that has none of these gets them"));
  form->addRow(_note);
  form->addRow(buttons);
  setMinimumWidth(440);
  connect(_name, &QLineEdit::textChanged, this, &PhSaveMotionDialog::look);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  look();
}

void PhSaveMotionDialog::look() {
  const bool isThere = PhOwnMotions::has(name().toStdString());
  _note->setText(isThere ? tr("There is a motion of this name. It goes to the "
                              "trash, and this one takes its place.")
                         : tr("It is under My Motions in the Motion menu then, "
                              "in every project."));
  _save->setText(isThere ? tr("Replace") : tr("Save"));
  _save->setEnabled(!name().isEmpty());
}

QString PhSaveMotionDialog::name() const { return _name->text().trimmed(); }

std::optional<bool> PhSaveMotionDialog::comesTo() const {
  const QVariant side = _side->currentData();
  return side.isValid() ? std::optional(side.toBool()) : std::nullopt;
}

bool PhSaveMotionDialog::withOutlines() const { return _outlines->isChecked(); }
