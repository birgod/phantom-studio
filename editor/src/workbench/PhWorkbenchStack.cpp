#include "workbench/PhWorkbenchStack.hpp"

#include "common/PhEditorState.hpp"

#include <QHBoxLayout>
#include <QStackedWidget>
#include <QVariantMap>
#include <algorithm>

PhWorkbenchStack::PhWorkbenchStack(PhEditorState *state, QWidget *bar,
                                   QWidget *parent)
    : QWidget(parent), _state(state), _area(new QWidget(this)),
      _stack(new QStackedWidget(_area)) {
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  layout->addWidget(bar);
  layout->addWidget(_area, 1);
  auto *areaLayout = new QHBoxLayout(_area);
  areaLayout->setContentsMargins(0, 0, 0, 0);
  areaLayout->addWidget(_stack);
  connect(_state, &PhEditorState::workbenchRequested, this,
          [this](const QString &id) { setCurrent(id); });
}

bool PhWorkbenchStack::add(const PhWorkbench &workbench) {
  if (find(workbench.id))
    return false;
  auto at = _workbenches.end();
  if (workbench.docked)
    if (const auto last =
            std::find_if(_workbenches.rbegin(), _workbenches.rend(),
                         [](const PhWorkbench &each) { return each.docked; });
        last != _workbenches.rend())
      at = last.base();
  _workbenches.insert(at, workbench);
  if (_stack->indexOf(workbench.content) < 0)
    _stack->addWidget(workbench.content);
  if (_current.isEmpty() && (!workbench.needsProject || _projectOpen))
    setCurrent(workbench.id);
  publish();
  return true;
}

void PhWorkbenchStack::remove(const QString &id) {
  const auto it = std::ranges::find(_workbenches, id, &PhWorkbench::id);
  if (it == _workbenches.end())
    return;
  const auto index = it - _workbenches.begin();
  if (_current == id)
    for (auto above = index; above-- > 0;)
      if (setCurrent(_workbenches[above].id))
        break;
  QWidget *content = _workbenches[index].content;
  _workbenches.removeAt(index);
  if (std::ranges::find(_workbenches, content, &PhWorkbench::content) ==
      _workbenches.end()) {
    _stack->removeWidget(content);
    delete content;
  }
  publish();
}

void PhWorkbenchStack::setTitle(const QString &id, const QString &title) {
  const auto it = std::ranges::find(_workbenches, id, &PhWorkbench::id);
  if (it == _workbenches.end())
    return;
  it->title = title;
  publish();
}

bool PhWorkbenchStack::setCurrent(const QString &id) {
  const PhWorkbench *workbench = find(id);
  if (!workbench || (workbench->needsProject && !_projectOpen))
    return false;
  if (_current != id) {
    _current = id;
    _stack->setCurrentWidget(workbench->content);
    _state->setCurrentWorkbench(id);
    emit currentChanged(id);
  }
  // Chosen, it takes the keyboard: Home's form is typed into straight away.
  workbench->content->setFocus(Qt::OtherFocusReason);
  return true;
}

QString PhWorkbenchStack::current() const { return _current; }

void PhWorkbenchStack::setProjectOpen(bool open) {
  if (_projectOpen == open)
    return;
  _projectOpen = open;
  publish();
  if (const PhWorkbench *front = find(_current);
      front && front->needsProject && !open)
    for (const PhWorkbench &workbench : _workbenches)
      if (!workbench.needsProject && setCurrent(workbench.id))
        break;
}

void PhWorkbenchStack::setContentMargin(int margin) {
  _area->layout()->setContentsMargins(0, margin, margin, margin);
}

const PhWorkbench *PhWorkbenchStack::find(const QString &id) const {
  for (const PhWorkbench &workbench : _workbenches)
    if (workbench.id == id)
      return &workbench;
  return nullptr;
}

void PhWorkbenchStack::publish() {
  QVariantList list;
  for (const PhWorkbench &workbench : _workbenches)
    list.push_back(
        QVariantMap{{"id", workbench.id},
                    {"title", workbench.title},
                    {"icon", workbench.icon},
                    {"enabled", !workbench.needsProject || _projectOpen},
                    {"docked", workbench.docked}});
  _state->setWorkbenches(list);
}
