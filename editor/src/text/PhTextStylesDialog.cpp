#include "text/PhTextStylesDialog.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>
#include <utility>

namespace {
constexpr QSize kPicture(176, 100);
constexpr QSize kCell(192, 134);

// On something darker where light is added, and else on what both white and
// black letters are seen on.
QPixmap pixmapOf(const PhTextStyles::Sample &sample,
                 const PhTextStyles::Style &style, qreal ratio) {
  const QSize size = kPicture * ratio;
  QPixmap pixmap(size);
  pixmap.fill(Qt::transparent);
  {
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath ground;
    ground.addRoundedRect(QRectF(QPointF(), QSizeF(size)), 6.0 * ratio,
                          6.0 * ratio);
    painter.fillPath(ground, style.glow.isNull() ? QColor(92, 100, 114)
                                                 : QColor(20, 20, 28));
    painter.setClipPath(ground);
    painter.drawImage(0, 0, PhTextStyles::picture(sample, style, size));
  }
  pixmap.setDevicePixelRatio(ratio);
  return pixmap;
}

// The same with a frame for the chosen one, which would else be tinted.
QIcon iconOf(const QPixmap &pixmap, const QColor &frame) {
  constexpr qreal kFrame = 3.0;
  QPixmap chosen = pixmap;
  {
    QPainter painter(&chosen);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(frame, kFrame));
    constexpr qreal kIn = kFrame / 2.0;
    painter.drawRoundedRect(
        QRectF(QPointF(), QSizeF(kPicture)).adjusted(kIn, kIn, -kIn, -kIn), 5.0,
        5.0);
  }
  QIcon icon(pixmap);
  icon.addPixmap(chosen, QIcon::Selected);
  return icon;
}
} // namespace

PhTextStylesDialog::PhTextStylesDialog(PhTextStyles::Sample sample,
                                       PhTextStyles::Style now, QWidget *parent)
    : QDialog(parent), _sample(std::move(sample)), _now(std::move(now)),
      _list(new QListWidget), _name(new QLineEdit),
      _save(new QPushButton(tr("Save"))),
      _remove(new QPushButton(tr("Delete"))), _use(new QPushButton(tr("Use"))),
      _note(new QLabel) {
  setWindowTitle(tr("Text Styles"));
  _list->setViewMode(QListView::IconMode);
  _list->setMovement(QListView::Static);
  _list->setResizeMode(QListView::Adjust);
  _list->setUniformItemSizes(true);
  _list->setIconSize(kPicture);
  _list->setGridSize(kCell);
  _list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);

  _name->setPlaceholderText(tr("Keep how the text looks now under this name"));
  _note->setWordWrap(true);
  _remove->setToolTip(tr("Moves the chosen style of yours to the trash"));
  auto *cancel = new QPushButton(tr("Cancel"));
  // Enter in the name keeps it, and in the list takes one: none for all.
  for (QPushButton *button : {_save, _remove, _use, cancel})
    button->setAutoDefault(false);

  auto *keep = new QHBoxLayout;
  keep->addWidget(_name, 1);
  keep->addWidget(_save);
  auto *buttons = new QHBoxLayout;
  buttons->addWidget(_remove);
  buttons->addStretch(1);
  buttons->addWidget(cancel);
  buttons->addWidget(_use);
  auto *all = new QVBoxLayout(this);
  all->addWidget(_list, 1);
  all->addLayout(keep);
  all->addWidget(_note);
  all->addLayout(buttons);
  // Four of them beside one another, and a bar to scroll by.
  resize(4 * kCell.width() + 60, 660);

  connect(_list, &QListWidget::itemSelectionChanged, this, [this] { look(); });
  connect(_list, &QListWidget::itemActivated, this, [this] {
    if (current())
      accept();
  });
  connect(_name, &QLineEdit::textChanged, this, [this] { look(); });
  connect(_name, &QLineEdit::returnPressed, this, &PhTextStylesDialog::save);
  connect(_save, &QPushButton::clicked, this, &PhTextStylesDialog::save);
  connect(_remove, &QPushButton::clicked, this,
          &PhTextStylesDialog::removeCurrent);
  connect(_use, &QPushButton::clicked, this, &QDialog::accept);
  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
  fill({});
}

std::optional<PhTextStyles::Style> PhTextStylesDialog::style() const {
  const Entry *entry = current();
  return entry ? std::optional(entry->style) : std::nullopt;
}

const PhTextStylesDialog::Entry *PhTextStylesDialog::current() const {
  // Not the current one: the first is as soon as the list has the focus.
  const QList<QListWidgetItem *> chosen = _list->selectedItems();
  const int row = chosen.isEmpty() ? -1 : _list->row(chosen.front());
  return row >= 0 && static_cast<size_t>(row) < _entries.size()
             ? &_entries[static_cast<size_t>(row)]
             : nullptr;
}

void PhTextStylesDialog::add(const std::string &name, Entry entry) {
  auto *item = new QListWidgetItem(
      iconOf(pixmapOf(_sample, entry.style, devicePixelRatioF()),
             palette().color(QPalette::Highlight)),
      QString::fromStdString(name));
  item->setToolTip(entry.id.empty() ? QString()
                                    : tr("One of yours, in every project"));
  _entries.push_back(std::move(entry));
  _list->addItem(item);
}

void PhTextStylesDialog::fill(const std::string &chosen) {
  {
    const QSignalBlocker blocker(_list);
    _entries.clear();
    _list->clear();
    for (const PhTextStyles::Preset &preset : PhTextStyles::presets())
      add(preset.name, {{}, preset.style});
    for (const PhTextStyles::Saved &saved : PhTextStyles::all())
      if (auto style = PhTextStyles::read(saved.id))
        add(saved.name, {saved.id, std::move(*style)});
    for (size_t i = 0; i < _entries.size(); ++i)
      if (chosen.empty() ? _entries[i].style == _now
                         : _entries[i].id == chosen) {
        _list->setCurrentRow(static_cast<int>(i));
        break;
      }
  }
  if (const auto chosenItems = _list->selectedItems(); !chosenItems.isEmpty())
    _list->scrollToItem(chosenItems.front());
  look();
}

void PhTextStylesDialog::look() {
  const Entry *entry = current();
  _use->setEnabled(entry);
  _remove->setEnabled(entry && !entry->id.empty());
  const QString name = _name->text().trimmed();
  const bool isThere = PhTextStyles::has(name.toStdString());
  _save->setText(isThere ? tr("Replace") : tr("Save"));
  _save->setEnabled(!name.isEmpty());
  _note->setText(isThere
                     ? tr("There is a style of yours of this name. It goes to "
                          "the trash, and this one takes its place.")
                     : QString());
  _note->setVisible(isThere);
}

void PhTextStylesDialog::save() {
  const QString name = _name->text().trimmed();
  if (name.isEmpty())
    return;
  std::string error;
  const std::string id = PhTextStyles::save(_now, name.toStdString(), error);
  if (id.empty()) {
    _note->setText(QString::fromStdString(error));
    _note->setVisible(true);
    return;
  }
  _name->clear();
  fill(id);
}

void PhTextStylesDialog::removeCurrent() {
  const Entry *entry = current();
  if (!entry || entry->id.empty())
    return;
  if (!PhTextStyles::remove(entry->id)) {
    _note->setText(tr("It could not be moved to the trash."));
    _note->setVisible(true);
    return;
  }
  fill({});
}