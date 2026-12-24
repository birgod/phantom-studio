#include "graph/nodes/os/PhFolderNode.hpp"

#include "asset/PhAssetTypeDesc.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhString.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhListValue.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhFolderWatch.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <deque>
#include <format>
#include <optional>
#include <utility>

namespace {

// Those the engine opens as one, plugins' formats too.
std::vector<std::string> extensionsOf(PhFolderFiles kind) {
  switch (kind) {
  case PhFolderFiles::Any:
    break;
  case PhFolderFiles::Images:
    return PhAssetTypes::describe("ImageTextureResource").extensions;
  case PhFolderFiles::Movies:
    return PhAssetTypes::describe("MovieResource").extensions;
  case PhFolderFiles::Sounds:
    return PhAssetTypes::describe("AudioClipResource").extensions;
  }
  return {};
}

std::string nameOf(const std::string &path) {
  const size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

struct PhFolderNode::Impl {
  explicit Impl(PhFolderNode *node) : status(node) {}

  std::string path;
  PhFolderFiles kind = PhFolderFiles::Any;
  std::string pattern;
  bool subfolders = false;
  PhFolderOrder order = PhFolderOrder::Name;
  bool existingToo = false;
  PhStatus status;

  // While the graph runs, and there is a folder.
  std::unique_ptr<PhFolderWatch> watch;
  bool stale = true; // it watches for something else
  std::deque<PhFileEvent> events;
  std::shared_ptr<const PhFolderWatch::Listing> shown;
  std::optional<PhFolderOrder> shownIn;

  std::unique_ptr<PhFolderWatch> begin() const {
    if (path.empty())
      return nullptr;
    PhFolderWatch::Settings settings;
    settings.path = path;
    settings.extensions = extensionsOf(kind);
    for (const std::string_view part : PhString::split(pattern, ';'))
      if (const std::string one(PhString::trim(part)); !one.empty())
        settings.patterns.push_back(one);
    settings.subfolders = subfolders;
    settings.tellExisting = existingToo;
    return std::make_unique<PhFolderWatch>(std::move(settings));
  }
};

PhFolderNode::PhFolderNode() : _impl(std::make_unique<Impl>(this)) {
  setName("Folder");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("files", "json");
  addOutput("count", "number");
  addOutput("file", "string");
  addOutput("name", "string");
  addExecOutput("added");
  addExecOutput("changed");
  addExecOutput("removed");
}

PhFolderNode::~PhFolderNode() = default;

const std::string &PhFolderNode::path() const { return _impl->path; }
void PhFolderNode::setPath(const std::string &path) {
  std::string shortened = PhFilePath::shorten(path);
  if (_impl->path == shortened)
    return;
  _impl->path = std::move(shortened);
  _impl->stale = true;
  notifyPropertyChanged("path");
}

#define PH_FOLDER_SETTING(Type, field, Set)                                    \
  Type PhFolderNode::field() const { return _impl->field; }                    \
  void PhFolderNode::Set(Type value) {                                         \
    if (_impl->field == value)                                                 \
      return;                                                                  \
    _impl->field = value;                                                      \
    _impl->stale = true;                                                       \
    notifyPropertyChanged(#field);                                             \
  }

PH_FOLDER_SETTING(PhFolderFiles, kind, setKind)
PH_FOLDER_SETTING(const std::string &, pattern, setPattern)
PH_FOLDER_SETTING(bool, subfolders, setSubfolders)
PH_FOLDER_SETTING(bool, existingToo, setExistingToo)

#undef PH_FOLDER_SETTING

PhFolderOrder PhFolderNode::order() const { return _impl->order; }
void PhFolderNode::setOrder(PhFolderOrder order) {
  if (_impl->order == order)
    return;
  _impl->order = order;
  notifyPropertyChanged("order");
}

PhDiagnostic PhFolderNode::status() const { return _impl->status.get(); }

void PhFolderNode::onStart() {
  PhGraphNode::onStart();
  _impl->stale = true;
  findOutput("file")->setValue(PhVariant(std::string()));
  findOutput("name")->setValue(PhVariant(std::string()));
}

void PhFolderNode::onStop() {
  _impl->watch.reset();
  _impl->events.clear();
  _impl->status.notInUse();
  PhGraphNode::onStop();
}

void PhFolderNode::process() {
  Impl &d = *_impl;
  if (std::exchange(d.stale, false)) {
    d.watch.reset();
    d.watch = d.begin();
    d.events.clear();
    d.shown.reset();
  }
  if (!d.watch) {
    d.status.info("Choose the folder.");
    findOutput("files")->setValue(phListValue({}));
    findOutput("count")->setValue(PhVariant(0));
    return;
  }

  // ⚠️ Before the listing: a file whose pulse comes is in the list then.
  for (PhFileEvent &event : d.watch->poll())
    d.events.push_back(std::move(event));
  const auto listing = d.watch->listing();
  if (listing != d.shown || d.shownIn != d.order) {
    d.shown = listing;
    d.shownIn = d.order;
    std::vector<const PhFolderWatch::File *> files;
    for (const auto &file : listing->files)
      files.push_back(&file);
    if (d.order != PhFolderOrder::Name)
      std::ranges::stable_sort(files, [&](const auto *a, const auto *b) {
        return d.order == PhFolderOrder::NewestFirst ? a->changed > b->changed
                                                     : a->changed < b->changed;
      });
    PhValueList list;
    for (const auto *file : files)
      list.emplace_back(file->path);
    findOutput("files")->setValue(phListValue(std::move(list)));
    findOutput("count")->setValue(
        PhVariant(static_cast<int64_t>(files.size())));
    if (!listing->error.empty())
      d.status.error(
          std::format("The folder cannot be read: {}", listing->error));
    else if (!listing->wasRead)
      d.status.info("Looking into the folder.");
    else if (listing->isTooMany)
      d.status.warning(std::format("More than {} files: only some are here.",
                                   PhFolderWatch::MostFiles));
    else
      d.status.ok(std::format("{} files.", files.size()));
  }

  if (d.events.empty())
    return;
  const PhFileEvent event = std::move(d.events.front());
  d.events.pop_front();
  findOutput("file")->setValue(PhVariant(event.path));
  findOutput("name")->setValue(PhVariant(nameOf(event.path)));
  trigger(event.change == PhFileChange::Created    ? "added"
          : event.change == PhFileChange::Modified ? "changed"
                                                   : "removed");
}

PH_REGISTRATION {
  PhEnum<PhFolderFiles>("FolderFiles")
      .module("Graph")
      .value("Any", PhFolderFiles::Any)
      .value("Images", PhFolderFiles::Images)
      .value("Movies", PhFolderFiles::Movies)
      .value("Sounds", PhFolderFiles::Sounds);
  PhEnum<PhFolderOrder>("FolderOrder")
      .module("Graph")
      .value("Name", PhFolderOrder::Name)
      .value("NewestFirst", PhFolderOrder::NewestFirst)
      .value("OldestFirst", PhFolderOrder::OldestFirst);

  using Folder = PhFolderNode;
  PhType<Folder>("FolderNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "OS")
      .typeMeta(PhMeta::Description,
                "The files of a folder, and a pulse for each that comes, "
                "changes or goes: file says which. One still being copied is "
                "told of once it is whole. Give the path of Image Load a pin "
                "and connect file to it, to show each picture that comes.")
      .property("path", &Folder::path, &Folder::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .property("kind", &Folder::kind, &Folder::setKind)
      .property("pattern", &Folder::pattern, &Folder::setPattern)
      .meta(PhMeta::Description,
            "Only files with such a name: guest_*; *.csv. * is anything, ? is "
            "one letter.")
      .property("subfolders", &Folder::subfolders, &Folder::setSubfolders)
      .meta(PhMeta::Description, "Those in the folders inside of it too.")
      .property("order", &Folder::order, &Folder::setOrder)
      .meta(PhMeta::Description,
            "Of files. Newest and oldest go by when they were last written.")
      .property("existingToo", &Folder::existingToo, &Folder::setExistingToo)
      .meta(PhMeta::Description,
            "When the graph starts, the files already there are added too, one "
            "after the other.")
      .readOnlyProperty("status", &Folder::status);
}
