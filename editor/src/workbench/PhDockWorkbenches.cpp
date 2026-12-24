#include "workbench/PhDockWorkbenches.hpp"

#include "workbench/PhDockArrangement.hpp"
#include "workbench/PhWorkbenchStack.hpp"
#include <core/PhLog.hpp>

#include <QJsonDocument>
#include <QUuid>
#include <algorithm>
#include <utility>

#include <QFlexDock/DockManager.h>
#include <QFlexDock/DockPanel.h>
#include <QFlexDock/DockWorkspace.h>

using QFlexDock::DockArea;
using QFlexDock::DockPanel;

PhDockWorkbenches::PhDockWorkbenches(QFlexDock::DockManager *manager,
                                     QFlexDock::DockWorkspace *workspace,
                                     PhWorkbenchStack *stack,
                                     PhLayoutConfig *session, Panels panels,
                                     QObject *parent)
    : QObject(parent), _manager(manager), _workspace(workspace), _stack(stack),
      _session(session), _panels(std::move(panels)) {
  _stack->add({kEditWorkbench, tr("Edit"), "layout-board-split", true,
               _workspace, true});
  connect(_stack, &PhWorkbenchStack::currentChanged, this,
          &PhDockWorkbenches::workbenchShown);
}

void PhDockWorkbenches::load(
    const std::vector<PhDockWorkbenchConfig> &workbenches) {
  for (const PhDockWorkbenchConfig &workbench : workbenches) {
    const QString id = QString::fromStdString(workbench.id);
    if (id.isEmpty() || find(id))
      continue;
    _saved.push_back(workbench);
    if (id != kEditWorkbench)
      show(workbench);
  }
}

void PhDockWorkbenches::setDefaultArrangement() {
  _default = workspaceArrangement();
}

void PhDockWorkbenches::showDefaultArrangement() {
  apply(_default);
  // A plugin's panels came after the default was taken.
  _manager->openPanels(_panels.tools());
}

void PhDockWorkbenches::openSession(const QString &preferred) {
  const auto layouts = std::exchange(_session->templates, {});
  bool adopted = false;
  for (const PhLayoutTemplateConfig &layout : layouts) {
    const auto state = QByteArray::fromStdString(layout.state);
    if (state.isEmpty())
      continue;
    const QByteArray start = PhDockArrangement::withoutDocuments(state);
    const QString title = QString::fromStdString(layout.name);
    // The same one saved in another project is there already.
    const bool there = std::ranges::any_of(_saved, [&](const auto &each) {
      return each.title == layout.name && each.layout == start.toStdString();
    });
    if (there)
      continue;
    add(freeTitle(title), start, state);
    adopted = true;
  }
  if (adopted)
    emit savedChanged();

  // Of a workbench removed while another project was open.
  std::erase_if(_session->arrangements, [this](const auto &each) {
    return !contains(QString::fromStdString(each.workbench));
  });

  const QString last = QString::fromStdString(_session->workbench);
  _current = contains(preferred) ? preferred
             : contains(last)    ? last
                                 : kEditWorkbench;
  _session->workbench = _current.toStdString();
  arrange(_current);
}

void PhDockWorkbenches::keep() {
  // Before the first show the splitters still sit at sizeHint defaults, and
  // keeping that would bake a degenerate arrangement into the session.
  if (!_workspace->window()->isVisible())
    return;
  _session->workbench = _current.toStdString();
  setSessionArrangement(_current, workspaceArrangement());
}

bool PhDockWorkbenches::contains(const QString &id) const {
  return id == kEditWorkbench || isOwn(id);
}

bool PhDockWorkbenches::isOwn(const QString &id) const {
  return id != kEditWorkbench && find(id);
}

QString PhDockWorkbenches::title(const QString &id) const {
  if (id == kEditWorkbench)
    return tr("Edit");
  const PhDockWorkbenchConfig *workbench = find(id);
  return workbench ? QString::fromStdString(workbench->title) : QString();
}

QString PhDockWorkbenches::freeTitle(const QString &title) const {
  const auto taken = [this](const QString &candidate) {
    return candidate == tr("Edit") ||
           std::ranges::any_of(_saved, [&](const auto &each) {
             return each.title == candidate.toStdString();
           });
  };
  QString candidate = title;
  for (int n = 2; taken(candidate); ++n)
    candidate = QStringLiteral("%1 %2").arg(title).arg(n);
  return candidate;
}

QString PhDockWorkbenches::create(const QString &title) {
  const QByteArray arrangement = workspaceArrangement();
  const QString id =
      add(title, PhDockArrangement::withoutDocuments(arrangement), arrangement);
  emit savedChanged();
  return id;
}

QString PhDockWorkbenches::duplicate(const QString &id, const QString &title) {
  if (!contains(id))
    return {};
  const PhDockWorkbenchConfig *source = find(id);
  const QByteArray start =
      source ? QByteArray::fromStdString(source->layout) : QByteArray();
  const QString copy =
      add(title, start,
          id == _current ? workspaceArrangement() : sessionArrangement(id));
  emit savedChanged();
  return copy;
}

void PhDockWorkbenches::rename(const QString &id, const QString &title) {
  if (!isOwn(id))
    return;
  find(id)->title = title.toStdString();
  _stack->setTitle(id, title);
  emit savedChanged();
}

void PhDockWorkbenches::remove(const QString &id) {
  if (!isOwn(id))
    return;
  // In front, it is left for the one above it, which rearranges the panels.
  _stack->remove(id);
  if (_current == id) {
    _current = kEditWorkbench;
    _session->workbench = _current.toStdString();
    // Without a project the panels are put away, and stay so.
    if (!_workspace->panels().isEmpty())
      arrange(_current);
  }
  forgetSessionArrangement(id);
  std::erase_if(_saved,
                [&](const auto &each) { return each.id == id.toStdString(); });
  emit savedChanged();
}

void PhDockWorkbenches::keepAsStart(const QString &id) {
  const QByteArray arrangement =
      id == _current ? workspaceArrangement() : sessionArrangement(id);
  // Never in front here, it is as it starts already.
  if (!contains(id) || arrangement.isEmpty())
    return;
  if (!find(id)) // Edit, of which nothing is saved until now
    _saved.push_back({id.toStdString(), {}, {}});
  find(id)->layout =
      PhDockArrangement::withoutDocuments(arrangement).toStdString();
  emit savedChanged();
}

void PhDockWorkbenches::reset(const QString &id) {
  forgetSessionArrangement(id);
  if (id == _current)
    arrange(id);
}

void PhDockWorkbenches::resetToDefault(const QString &id) {
  if (id == _current)
    showDefaultArrangement();
  else if (contains(id))
    setSessionArrangement(id, _default);
}

void PhDockWorkbenches::workbenchShown(const QString &id) {
  // Home or a plugin's leaves the panels as they are, under it.
  if (id == _current || !contains(id))
    return;
  keep();
  _current = id;
  _session->workbench = id.toStdString();
  arrange(id);
}

void PhDockWorkbenches::arrange(const QString &id) {
  if (apply(sessionArrangement(id)))
    return;
  const PhDockWorkbenchConfig *workbench = find(id);
  if (workbench && apply(QByteArray::fromStdString(workbench->layout)))
    return;
  showDefaultArrangement();
}

// An arrangement places the panels it names. The others stay as they are, each
// at its default placement: a panel that is new to it. (A panel the user
// closed is one it knows, and closes.)
bool PhDockWorkbenches::apply(const QByteArray &arrangement) {
  if (arrangement.isEmpty())
    return false;
  const QStringList documents = _panels.documents();
  // For one with no place for documents: above the tool tabs, together.
  for (const QString &id : documents)
    if (DockPanel *panel = _manager->panel(id)) {
      QFlexDock::DockPlacement placement;
      placement.workspace = _workspace->workspaceId();
      const bool first = id == documents.front();
      placement.relativeTo = first ? QStringLiteral("log") : documents.front();
      placement.area = first ? DockArea::Top : DockArea::Center;
      placement.fraction = first ? 0.75 : -1.0;
      panel->setDefaultPlacement(placement);
    }
  // Refused, it is not a layout this build reads, and the panels stay as they
  // are.
  const QFlexDock::DockResult restored =
      _manager->restoreLayout(PhDockArrangement::withDocuments(
          arrangement, documents, _panels.currentDocument()));
  if (!restored)
    PH_LOG_WARN("A panel arrangement was not restored: {}",
                restored.message().toStdString());
  return bool(restored);
}

// One line of JSON: the files it is kept in are TOML, and have it as a string.
QByteArray PhDockWorkbenches::workspaceArrangement() const {
  return QJsonDocument::fromJson(_manager->saveLayout())
      .toJson(QJsonDocument::Compact);
}

QByteArray PhDockWorkbenches::sessionArrangement(const QString &id) const {
  for (const PhDockArrangementConfig &each : _session->arrangements)
    if (each.workbench == id.toStdString())
      return QByteArray::fromStdString(each.state);
  return {};
}

void PhDockWorkbenches::setSessionArrangement(const QString &id,
                                              const QByteArray &arrangement) {
  for (PhDockArrangementConfig &each : _session->arrangements)
    if (each.workbench == id.toStdString()) {
      each.state = arrangement.toStdString();
      return;
    }
  _session->arrangements.push_back(
      {id.toStdString(), arrangement.toStdString()});
}

void PhDockWorkbenches::forgetSessionArrangement(const QString &id) {
  std::erase_if(_session->arrangements, [&](const auto &each) {
    return each.workbench == id.toStdString();
  });
}

const PhDockWorkbenchConfig *PhDockWorkbenches::find(const QString &id) const {
  const auto it =
      std::ranges::find(_saved, id.toStdString(), &PhDockWorkbenchConfig::id);
  return it == _saved.end() ? nullptr : &*it;
}

PhDockWorkbenchConfig *PhDockWorkbenches::find(const QString &id) {
  return const_cast<PhDockWorkbenchConfig *>(std::as_const(*this).find(id));
}

QString PhDockWorkbenches::add(const QString &title, const QByteArray &start,
                               const QByteArray &arrangement) {
  // Never a plugin's ("<plugin>.<id>") or one of the editor's own.
  const QString id = QStringLiteral("dock:") +
                     QUuid::createUuid().toString(QUuid::WithoutBraces);
  _saved.push_back(
      {id.toStdString(), title.toStdString(), start.toStdString()});
  if (!arrangement.isEmpty())
    setSessionArrangement(id, arrangement);
  show(_saved.back());
  return id;
}

void PhDockWorkbenches::show(const PhDockWorkbenchConfig &workbench) {
  // No icon: the bar has the first letter of its title.
  _stack->add({QString::fromStdString(workbench.id),
               QString::fromStdString(workbench.title), QString(), true,
               _workspace, true});
}
