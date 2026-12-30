#include "timeline/PhMotionLayersDialog.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>

namespace {
// Beyond as many of them there is a bar to scroll by.
constexpr size_t kMostShown = 10;
} // namespace

PhMotionLayersDialog::PhMotionLayersDialog(const QString &motion,
                                           const std::vector<Layer> &layers,
                                           QWidget *parent)
    : QDialog(parent) {
  setWindowTitle(tr("Put \"%1\" On").arg(motion));
  auto *rows = new QWidget;
  auto *grid = new QGridLayout(rows);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setColumnStretch(2, 1);
  for (size_t i = 0; i < layers.size(); ++i) {
    const Layer &layer = layers[i];
    const int row = static_cast<int>(i);
    auto *name = new QLabel(layer.name);
    name->setTextFormat(Qt::PlainText);
    auto *what = new QLabel(layer.what);
    what->setTextFormat(Qt::PlainText);
    what->setEnabled(false);
    auto *on = new QComboBox;
    on->setMinimumWidth(200);
    on->addItem(tr("Nothing"), QString());
    for (const auto &[id, called] : layer.choices)
      on->addItem(called, id);
    on->setCurrentIndex(std::max(on->findData(layer.on), 0));
    connect(on, &QComboBox::currentIndexChanged, this,
            [this, i] { choose(i); });
    grid->addWidget(name, row, 0);
    grid->addWidget(what, row, 1);
    grid->addWidget(on, row, 2);
    _rows.push_back(on);
  }

  auto *all = new QVBoxLayout(this);
  if (layers.size() > kMostShown) {
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setWidget(rows);
    all->addWidget(area);
    resize(rows->sizeHint().width() + 60, 440);
  } else {
    all->addWidget(rows);
  }
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  _put = buttons->addButton(tr("Put"), QDialogButtonBox::AcceptRole);
  _put->setDefault(true);
  all->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  _were = objectIds();
  choose(0);
}

QStringList PhMotionLayersDialog::objectIds() const {
  QStringList ids;
  for (const QComboBox *row : _rows)
    ids.push_back(row->currentData().toString());
  return ids;
}

void PhMotionLayersDialog::choose(size_t row) {
  if (row < _rows.size()) {
    const QString is = _rows[row]->currentData().toString();
    const QString was = _were[static_cast<qsizetype>(row)];
    for (size_t i = 0; i < _rows.size() && !is.isEmpty(); ++i) {
      if (i == row || _rows[i]->currentData().toString() != is)
        continue;
      // It has nothing where that is none it could go on.
      const QSignalBlocker blocker(_rows[i]);
      _rows[i]->setCurrentIndex(std::max(_rows[i]->findData(was), 0));
    }
  }
  _were = objectIds();
  _put->setEnabled(std::ranges::any_of(
      _were, [](const QString &id) { return !id.isEmpty(); }));
}
