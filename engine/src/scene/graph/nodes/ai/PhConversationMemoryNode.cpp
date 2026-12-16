#include "scene/graph/nodes/ai/PhConversationMemoryNode.hpp"

#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/database/PhDatabaseResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <stdexcept>

std::shared_ptr<PhMemoryConversationStore> phMemoryConversations() {
  static const auto store = std::make_shared<PhMemoryConversationStore>();
  return store;
}

struct PhConversationMemoryNode::Impl {
  std::string key = "default";
  PhConversationStoreKind store = PhConversationStoreKind::Memory;
  PhRef<PhDatabaseResource> database;
  std::string table = "conversations";
  int keep = 20;
};

PhConversationMemoryNode::PhConversationMemoryNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Conversation Memory");
  addOutput("conversation", kLinkType);
}

PhConversationMemoryNode::~PhConversationMemoryNode() = default;

const std::string &PhConversationMemoryNode::key() const { return _impl->key; }
void PhConversationMemoryNode::setKey(const std::string &key) {
  if (_impl->key == key)
    return;
  _impl->key = key;
  syncHoles({_impl->key});
  notifyPropertyChanged("key");
}

PhConversationStoreKind PhConversationMemoryNode::store() const {
  return _impl->store;
}
void PhConversationMemoryNode::setStore(PhConversationStoreKind store) {
  if (_impl->store == store)
    return;
  _impl->store = store;
  notifyPropertyChanged("store");
}

PhRef<PhDatabaseResource> PhConversationMemoryNode::database() const {
  return _impl->database.shared();
}
void PhConversationMemoryNode::setDatabase(PhRef<PhDatabaseResource> database) {
  if (_impl->database.shared() == database.shared())
    return;
  _impl->database = database.shared();
  notifyPropertyChanged("database");
}

const std::string &PhConversationMemoryNode::table() const {
  return _impl->table;
}
void PhConversationMemoryNode::setTable(const std::string &table) {
  if (_impl->table == table)
    return;
  _impl->table = table;
  notifyPropertyChanged("table");
}

int PhConversationMemoryNode::keep() const { return _impl->keep; }
void PhConversationMemoryNode::setKeep(int messages) {
  messages = std::max(1, messages);
  if (_impl->keep == messages)
    return;
  _impl->keep = messages;
  notifyPropertyChanged("keep");
}

PhDiagnostic PhConversationMemoryNode::status() const {
  if (_impl->store == PhConversationStoreKind::Database &&
      !_impl->database.shared())
    return PhDiagnostic::error("Choose a Database asset to keep it in.");
  if (_impl->key.find_first_not_of(" \t") == std::string::npos)
    return PhDiagnostic::error("Name the conversation: its key.");
  return PhDiagnostic::ok({});
}

std::shared_ptr<PhConversationMemory>
PhConversationMemoryNode::memory(std::string &error,
                                 std::stop_token stop) const {
  error.clear();
  if (const PhDiagnostic diagnostic = status();
      diagnostic.severity == PhSeverity::Error) {
    error = diagnostic.message;
    return nullptr;
  }
  auto memory = std::make_shared<PhConversationMemory>();
  memory->key = filled(_impl->key);
  memory->keep = static_cast<size_t>(_impl->keep);
  if (memory->key.empty()) {
    error = "the conversation's key is empty: what fills " + _impl->key +
            " has no value yet";
    return nullptr;
  }
  try {
    switch (_impl->store) {
    case PhConversationStoreKind::Memory:
      memory->store = phMemoryConversations();
      break;
    case PhConversationStoreKind::File:
      memory->store = std::make_shared<PhFileConversationStore>(
          PhFilePath::projectRoot() / ".phantom" / "conversations");
      break;
    case PhConversationStoreKind::Database:
      memory->store = std::make_shared<PhDatabaseConversationStore>(
          _impl->database.shared(), _impl->table, std::move(stop));
      break;
    }
  } catch (const std::exception &e) {
    error = e.what();
    return nullptr;
  }
  return memory;
}

void PhConversationMemoryNode::clear() {
  std::string error;
  if (auto memory = this->memory(error, {}))
    try {
      memory->store->clear(memory->key);
    } catch (const std::exception &) {
      // Nothing kept that could be reached: nothing to forget.
    }
}

void PhConversationMemoryNode::process() {
  if (auto *out = findOutput("conversation"))
    out->setValue(PhVariant(getId()));
}

std::shared_ptr<PhConversationMemory>
phTakeConversation(const PhGraphNode &node, std::string &error,
                   std::stop_token stop) {
  error.clear();
  const auto *wired = dynamic_cast<const PhConversationMemoryNode *>(
      node.wiredInto("conversation"));
  return wired ? wired->memory(error, std::move(stop)) : nullptr;
}

PH_REGISTRATION {
  PhType<PhConversationMemoryNode>("ConversationMemoryNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Conversation Memory"))
      .type_meta(PhMeta::Description,
                 "What was said before, kept by key between runs: wire "
                 "`memory` to an LLM or Agent node's `memory`, and it goes on "
                 "with the conversation under that key.")
      .begin_enum<PhConversationStoreKind>("ConversationStoreKind")
      .value("Memory", PhConversationStoreKind::Memory)
      .value("File", PhConversationStoreKind::File)
      .value("Database", PhConversationStoreKind::Database)
      .end_enum()
      .property("key", &PhConversationMemoryNode::key,
                &PhConversationMemoryNode::setKey)
      .meta(PhMeta::TextTemplate, true)
      .meta(PhMeta::Description,
            "Which conversation: {{user}} keeps one for each user. The same "
            "key is the same conversation, in any graph that uses it.")
      .property(
          "store",
          [](const PhConversationMemoryNode &n) {
            return static_cast<int>(n.store());
          },
          [](PhConversationMemoryNode &n, int v) {
            n.setStore(static_cast<PhConversationStoreKind>(v));
          })
      .meta(PhMeta::Enum, "ConversationStoreKind")
      .meta(PhMeta::Description,
            "Where it is kept. Memory: until the engine stops. File: in the "
            "project's .phantom folder, on this machine. Database: a table "
            "of a Database asset, one row per message.")
      .property("database", &PhConversationMemoryNode::database,
                &PhConversationMemoryNode::setDatabase)
      .meta(PhMeta::Description,
            "The Database asset it is kept in (store Database).")
      .property("table", &PhConversationMemoryNode::table,
                &PhConversationMemoryNode::setTable)
      .meta(PhMeta::Description,
            "The table it is kept in (store Database), made when missing.")
      .property("keep", &PhConversationMemoryNode::keep,
                &PhConversationMemoryNode::setKeep)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Messages a run brings along, the latest: a message and its "
            "reply are two.")
      .method("clear", &PhConversationMemoryNode::clear)
      .meta(PhMeta::Description,
            "Forgets the conversation under the key as it is now.")
      .readonly_property("status", &PhConversationMemoryNode::status)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Whether it can be kept where it is asked.");
}
