#include "resource/ai/PhKnowledgeBaseResource.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhEmbedder.hpp"
#include "ai/PhKnowledgeBase.hpp"
#include "ai/PhMemoryVectorIndex.hpp"
#include "ai/PhTextChunker.hpp"
#include "codec/PhCodecs.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/database/PhDatabaseResource.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <thread>

namespace {

namespace fs = std::filesystem;

struct Settings {
  std::string provider; // "" -> first embedding-capable provider
  std::vector<std::string> sources;
  int chunkSize = 500;
  int chunkOverlap = 50;
};

// FNV-1a: the same in every run and build, as a fingerprint kept in an id has
// to be.
struct Fingerprint {
  uint64_t value = 0xcbf29ce484222325ULL;
  Fingerprint &operator<<(std::string_view bytes) {
    for (const char c : bytes) {
      value ^= static_cast<unsigned char>(c);
      value *= 0x100000001b3ULL;
    }
    value ^= 0xff; // apart from what follows
    value *= 0x100000001b3ULL;
    return *this;
  }
  std::string hex() const { return std::format("{:016x}", value); }
};

std::optional<std::string> readBytes(const fs::path &file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return std::nullopt;
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

bool isHidden(const fs::path &path) {
  const std::string name = PhFilePath::toUtf8(path.filename());
  return name.size() > 1 && name.front() == '.';
}

// The files of the sources a document codec reads, by the name pieces are kept
// under; and the sources that are not there.
struct Listing {
  std::map<std::string, fs::path> files;
  std::vector<std::string> missing; // as the sources name them
};

Listing list(const std::vector<std::string> &sources) {
  Listing listing;
  const std::vector<std::string> readable =
      PhCodecExtensions("DocumentCodecInterface");
  const auto isReadable = [&](const fs::path &file) {
    std::string ext = PhFilePath::toUtf8(file.extension());
    if (!ext.empty())
      ext.erase(0, 1);
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return std::ranges::find(readable, ext) != readable.end();
  };
  for (const auto &source : sources) {
    if (source.empty())
      continue;
    const fs::path root = PhFilePath::resolve(source);
    std::error_code error;
    if (fs::is_regular_file(root, error)) {
      listing.files[PhFilePath::shorten(PhFilePath::toUtf8(root))] = root;
      continue;
    }
    if (!fs::is_directory(root, error)) {
      listing.missing.push_back(source);
      continue;
    }
    for (auto it = fs::recursive_directory_iterator(
             root, fs::directory_options::skip_permission_denied, error);
         it != fs::recursive_directory_iterator(); it.increment(error)) {
      if (error)
        break;
      if (isHidden(it->path())) {
        if (it->is_directory(error))
          it.disable_recursion_pending();
        continue;
      }
      if (it->is_regular_file(error) && isReadable(it->path()))
        listing.files[PhFilePath::shorten(PhFilePath::toUtf8(it->path()))] =
            it->path();
    }
  }
  return listing;
}

// The fingerprint of an id of a file's piece, by the file's name.
std::map<std::string, std::set<std::string>>
fingerprints(const std::vector<std::string> &ids) {
  std::map<std::string, std::set<std::string>> byFile;
  for (const auto &id : ids) {
    const std::string source = phKnowledgeSource(id);
    if (id.size() > source.size() + 17 && id[source.size()] == '@')
      byFile[source].insert(id.substr(source.size() + 1, 16));
  }
  return byFile;
}

// Under one of `roots` (as the sources name them, shortened).
bool isUnder(const std::string &file, const std::vector<std::string> &roots) {
  return std::ranges::any_of(roots, [&](const std::string &root) {
    return file == root || (file.starts_with(root) &&
                            (root.ends_with('/') || file[root.size()] == '/'));
  });
}

} // namespace

struct PhKnowledgeBaseResource::Impl {
  std::string path;
  PhRef<PhDatabaseResource> database;
  std::string table = "knowledge";
  PhKnowledgeBase knowledge;
  PhStatus status;
  bool loaded = false;

  mutable std::mutex settingsMutex;
  Settings settings;

  std::jthread worker;
  std::atomic<bool> working{false};
  std::atomic<bool> again{false};
  std::atomic<bool> clearFirst{false};

  Settings snapshot() const {
    std::lock_guard lock(settingsMutex);
    return settings;
  }

  // The file's records in memory, or the database's table.
  void useIndex() {
    if (const auto db = database.shared()) {
      knowledge.setIndex(std::make_unique<PhDatabaseVectorIndex>(db, table));
      return;
    }
    knowledge.setIndex(std::make_unique<PhMemoryVectorIndex>());
    if (!path.empty())
      knowledge.load(path); // absent file -> empty base
  }

  // Attach an embedder from PhAiServer if the base does not have one; why not
  // when there is none.
  std::string ensureEmbedder() {
    if (knowledge.hasEmbedder())
      return {};
    auto *server = PhEngine::getInstance().findSubsystem<PhAiServer>();
    if (!server)
      return "No AI server.";
    const std::string provider = snapshot().provider;
    if (auto embedder = phResolveEmbedder(*server, provider)) {
      knowledge.setEmbedder(std::move(embedder));
      return {};
    }
    return provider.empty()
               ? "No AI provider here embeds: add one that does (Ollama, "
                 "OpenAI) and name it in provider."
               : std::format("'{}' does not embed, or is not here.", provider);
  }

  // `text` cut and embedded. Empty with the reason in `error` when a piece
  // could not be.
  std::vector<std::pair<std::string, std::vector<float>>>
  embedPieces(const std::string &text, const Settings &s, std::string &error,
              const std::function<bool()> &giveUp = {}) {
    std::vector<std::pair<std::string, std::vector<float>>> pieces;
    if (error = ensureEmbedder(); !error.empty())
      return pieces;
    const auto embedder = knowledge.embedder();
    for (auto &chunk : phChunkText(
             text, {static_cast<size_t>(std::max(s.chunkSize, 1)),
                    static_cast<size_t>(std::max(s.chunkOverlap, 0))})) {
      if (giveUp && giveUp())
        return {};
      std::vector<float> vector = embedder->embed(chunk);
      if (vector.empty()) {
        error = std::format("{} gave no embedding (is it running?)",
                            embedder->displayName());
        return {};
      }
      pieces.emplace_back(std::move(chunk), std::move(vector));
    }
    return pieces;
  }

  void put(const std::string &prefix,
           std::vector<std::pair<std::string, std::vector<float>>> pieces) {
    // The old pieces go only once the new ones are all made: a search in
    // between finds the old ones.
    knowledge.removePrefix(prefix);
    for (size_t i = 0; i < pieces.size(); ++i)
      knowledge.add(prefix + std::to_string(i), std::move(pieces[i].first),
                    std::move(pieces[i].second));
  }

  void saveFile() {
    if (!database.shared() && !path.empty())
      knowledge.save(path);
  }

  void start() {
    again = true;
    if (working.exchange(true))
      return;
    if (worker.joinable())
      worker.join(); // one that had finished
    worker = std::jthread([this](std::stop_token stop) {
      for (;;) {
        while (again.exchange(false) && !stop.stop_requested())
          run(stop);
        working = false;
        // Asked between the last turn and here, it is this thread's still.
        if (!again || stop.stop_requested() || working.exchange(true))
          break;
      }
    });
  }

  void stop() {
    worker.request_stop();
    if (worker.joinable())
      worker.join();
    working = false;
  }

  void run(const std::stop_token &stop);
};

void PhKnowledgeBaseResource::Impl::run(const std::stop_token &stop) {
  const Settings s = snapshot();
  const auto giveUp = [&] { return stop.stop_requested() || again.load(); };
  if (const std::string why = ensureEmbedder(); !why.empty()) {
    status.error(why);
    return;
  }
  if (clearFirst.exchange(false))
    for (const auto &[file, unused] : fingerprints(knowledge.ids()))
      knowledge.removePrefix(file + "@");

  status.info("Looking for changes…");
  const Listing listing = list(s.sources);
  const std::string embedderName = knowledge.embedder()->name();
  const auto have = fingerprints(knowledge.ids());

  struct Todo {
    std::string name;
    fs::path file;
    std::string bytes;
    std::string fingerprint;
  };
  std::vector<Todo> todo;
  std::vector<std::string> failed;
  for (const auto &[name, file] : listing.files) {
    auto bytes = readBytes(file);
    if (!bytes) {
      failed.push_back(name + " (could not be opened)");
      continue;
    }
    const std::string fingerprint =
        (Fingerprint() << *bytes << std::to_string(s.chunkSize)
                       << std::to_string(s.chunkOverlap) << embedderName)
            .hex();
    const auto had = have.find(name);
    if (had != have.end() && had->second == std::set{fingerprint})
      continue;
    todo.push_back({name, file, std::move(*bytes), fingerprint});
  }

  // Gone from a folder that is there, or from the sources: out. What a
  // missing source gave stays.
  std::vector<std::string> missing;
  for (const auto &source : listing.missing)
    missing.push_back(
        PhFilePath::shorten(PhFilePath::toUtf8(PhFilePath::resolve(source))));
  bool changed = false;
  for (const auto &[name, unused] : have)
    if (!listing.files.contains(name) && !isUnder(name, missing)) {
      knowledge.removePrefix(name + "@");
      changed = true;
    }

  for (size_t i = 0; i < todo.size(); ++i) {
    if (giveUp())
      break;
    const Todo &item = todo[i];
    status.info(std::format("Reading {} of {}: {}", i + 1, todo.size(),
                            PhFilePath::toUtf8(item.file.filename())));
    PhDocumentText document;
    std::string error;
    if (!PhDecodeDocument(reinterpret_cast<const uint8_t *>(item.bytes.data()),
                          item.bytes.size(), document,
                          PhFilePath::toUtf8(item.file.extension()), &error)) {
      failed.push_back(std::format("{} ({})", item.name, error));
      continue;
    }
    auto pieces = embedPieces(document.text, s, error, giveUp);
    if (pieces.empty() && !error.empty()) {
      failed.push_back(std::format("{} ({})", item.name, error));
      continue;
    }
    if (giveUp())
      break;
    knowledge.removePrefix(item.name + "@");
    put(item.name + "@" + item.fingerprint + "#", std::move(pieces));
    changed = true;
  }
  if (changed)
    saveFile();
  if (giveUp())
    return;

  const size_t count = knowledge.size();
  std::string message =
      std::format("{} pieces from {} files", count, listing.files.size());
  for (const auto &source : listing.missing)
    failed.push_back(source + " (not there: what it gave is kept)");
  if (failed.empty()) {
    status.ok(message, {"update"});
    return;
  }
  message += "; not read: ";
  for (size_t i = 0; i < failed.size(); ++i)
    message += (i ? ", " : "") + failed[i];
  status.warning(message, {"update"});
}

PhKnowledgeBaseResource::PhKnowledgeBaseResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->status.setOwner(this);
}

PhKnowledgeBaseResource::~PhKnowledgeBaseResource() { _impl->stop(); }

bool PhKnowledgeBaseResource::loadSource(const std::string &path) {
  _impl->path = path;
  return true;
}

#define PH_KNOWLEDGE_SETTING(Type, Arg, Get, Set, field, name, Adjust)         \
  Type PhKnowledgeBaseResource::Get() const {                                  \
    std::lock_guard lock(_impl->settingsMutex);                                \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhKnowledgeBaseResource::Set(Arg value) {                               \
    {                                                                          \
      std::lock_guard lock(_impl->settingsMutex);                              \
      const Type adjusted = Adjust;                                            \
      if (_impl->settings.field == adjusted)                                   \
        return;                                                                \
      _impl->settings.field = adjusted;                                        \
    }                                                                          \
    if (std::string_view(name) == "provider")                                  \
      _impl->knowledge.setEmbedder(nullptr);                                   \
    if (_impl->loaded)                                                         \
      _impl->start();                                                          \
    markDirty();                                                               \
    notifyPropertyChanged(name);                                               \
  }

PH_KNOWLEDGE_SETTING(std::string, const std::string &, provider, setProvider,
                     provider, "provider", value)
PH_KNOWLEDGE_SETTING(std::vector<std::string>, const std::vector<std::string> &,
                     sources, setSources, sources, "sources", value)
PH_KNOWLEDGE_SETTING(int, int, chunkSize, setChunkSize, chunkSize, "chunkSize",
                     std::max(value, 20))
PH_KNOWLEDGE_SETTING(int, int, chunkOverlap, setChunkOverlap, chunkOverlap,
                     "chunkOverlap", std::max(value, 0))

#undef PH_KNOWLEDGE_SETTING

PhRef<PhDatabaseResource> PhKnowledgeBaseResource::database() const {
  return _impl->database.shared();
}
void PhKnowledgeBaseResource::setDatabase(PhRef<PhDatabaseResource> database) {
  if (_impl->database.shared() == database.shared())
    return;
  if (_impl->loaded) {
    _impl->stop();
    _impl->database = database.shared();
    _impl->useIndex();
    _impl->start();
  } else {
    _impl->database = database.shared();
  }
  markDirty();
  notifyPropertyChanged("database");
}

std::string PhKnowledgeBaseResource::table() const { return _impl->table; }
void PhKnowledgeBaseResource::setTable(const std::string &table) {
  if (_impl->table == table)
    return;
  if (_impl->loaded) {
    _impl->stop();
    _impl->table = table;
    _impl->useIndex();
    _impl->start();
  } else {
    _impl->table = table;
  }
  markDirty();
  notifyPropertyChanged("table");
}

void PhKnowledgeBaseResource::update() {
  if (_impl->loaded)
    _impl->start();
}

void PhKnowledgeBaseResource::rebuild() {
  if (!_impl->loaded)
    return;
  _impl->clearFirst = true;
  _impl->start();
}

bool PhKnowledgeBaseResource::isUpdating() const { return _impl->working; }

PhDiagnostic PhKnowledgeBaseResource::getStatus() const {
  return _impl->status.get();
}

int PhKnowledgeBaseResource::addText(const std::string &source,
                                     const std::string &text,
                                     std::string &error) {
  std::string why;
  if (source.empty())
    why = "name the source the text is of";
  else if (auto pieces = _impl->embedPieces(text, _impl->snapshot(), why);
           why.empty()) {
    const int count = static_cast<int>(pieces.size());
    _impl->put(source + "#", std::move(pieces));
    _impl->saveFile();
    return count;
  }
  error = why;
  return 0;
}

int PhKnowledgeBaseResource::addText(const std::string &source,
                                     const std::string &text) {
  std::string error;
  return addText(source, text, error);
}

int PhKnowledgeBaseResource::addFile(const std::string &path,
                                     std::string &error) {
  PhDocumentText document;
  if (!PhReadDocument(path, document, &error))
    return 0;
  return addText(
      PhFilePath::shorten(PhFilePath::toUtf8(PhFilePath::resolve(path))),
      document.text, error);
}

int PhKnowledgeBaseResource::addFile(const std::string &path) {
  std::string error;
  return addFile(path, error);
}

void PhKnowledgeBaseResource::removeSource(const std::string &source) {
  _impl->knowledge.removePrefix(source + "#");
  _impl->knowledge.removePrefix(source + "@");
  _impl->saveFile();
}

bool PhKnowledgeBaseResource::addDocument(const std::string &id,
                                          const std::string &text) {
  if (!_impl->ensureEmbedder().empty() || !_impl->knowledge.addText(id, text))
    return false;
  markDirty();
  return true;
}

std::vector<PhVectorMatch>
PhKnowledgeBaseResource::retrieve(const std::string &query, size_t k) {
  _impl->ensureEmbedder();
  return _impl->knowledge.retrieve(query, k);
}

size_t PhKnowledgeBaseResource::documentCount() const {
  return _impl->knowledge.size();
}

bool PhKnowledgeBaseResource::save() const {
  return _impl->path.empty() ? false : _impl->knowledge.save(_impl->path);
}
bool PhKnowledgeBaseResource::saveAs(const std::string &path) const {
  return _impl->knowledge.save(path);
}

void PhKnowledgeBaseResource::onLoad() {
  _impl->useIndex();
  _impl->loaded = true;
  if (!_impl->snapshot().sources.empty())
    _impl->start();
  else
    _impl->status.ok(std::format("{} pieces", _impl->knowledge.size()));
}

// Not clear(): with a database that would empty its table.
void PhKnowledgeBaseResource::onUnload() {
  _impl->stop();
  _impl->loaded = false;
  _impl->knowledge.setIndex(std::make_unique<PhMemoryVectorIndex>());
  _impl->status.notInUse();
}

PH_REGISTRATION {
  PhType<PhKnowledgeBaseResource>("KnowledgeBaseResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "AI")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "phkb")
      // New writes a .phkb as its source, for the pieces, and keeps the
      // settings as overrides: a .res of settings has no file of its own for
      // them, so every open embedded everything again, and with nothing to
      // embed with it answered from nothing.
      .type_meta(PhMeta::CreatesSourceFile, true)
      .readonly_property("status", &PhKnowledgeBaseResource::getStatus)
      .meta(PhMeta::Description,
            "How far it is in reading its sources, and what it could not "
            "read.")
      .property("provider", &PhKnowledgeBaseResource::provider,
                &PhKnowledgeBaseResource::setProvider)
      .meta(PhMeta::ProviderKind, "ai")
      .meta(PhMeta::Description,
            "The AI provider that embeds the pieces and the questions; the "
            "first that embeds when empty. Changing it reads everything "
            "again: embeddings of two models do not compare.")
      .property("sources", &PhKnowledgeBaseResource::sources,
                &PhKnowledgeBaseResource::setSources)
      .meta(PhMeta::Description,
            "Files and folders to read: text, Markdown, HTML, and PDF with "
            "the PDF plugin. Folders are read with what is inside them.")
      .property("chunkSize", &PhKnowledgeBaseResource::chunkSize,
                &PhKnowledgeBaseResource::setChunkSize)
      .meta(PhMeta::Min, 20)
      .meta(PhMeta::Unit, "characters")
      .meta(PhMeta::Description,
            "The longest a piece is. Pieces are cut at headings first, then "
            "paragraphs, lines, sentences and words.")
      .property("chunkOverlap", &PhKnowledgeBaseResource::chunkOverlap,
                &PhKnowledgeBaseResource::setChunkOverlap)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "characters")
      .meta(PhMeta::Description,
            "How much of the end of a piece the next one repeats, so what "
            "is cut in two is whole in one of them.")
      .property("database", &PhKnowledgeBaseResource::database,
                &PhKnowledgeBaseResource::setDatabase)
      .meta(PhMeta::Description,
            "Keep the records in a table of this Database asset rather than "
            "in the file: searched by the database (pgvector, MariaDB, "
            "DuckDB, SQLite) and shared with whatever else uses it.")
      .property("table", &PhKnowledgeBaseResource::table,
                &PhKnowledgeBaseResource::setTable)
      .meta(PhMeta::Description,
            "The table the records are kept in, with a database: (id, "
            "content, embedding), made when the first is added.")
      .readonly_property("documentCount",
                         &PhKnowledgeBaseResource::documentCount)
      .meta(PhMeta::Description, "How many pieces it has.")
      .method("update", &PhKnowledgeBaseResource::update)
      .meta(PhMeta::AssetAction, "Update")
      .meta(PhMeta::Description,
            "Reads the files of the sources that are new or changed, and "
            "takes out those gone, on a thread of its own.")
      .method("rebuild", &PhKnowledgeBaseResource::rebuild)
      .meta(PhMeta::AssetAction, "Rebuild")
      .meta(PhMeta::Description, "Reads every file of the sources again.")
      .method("addText", static_cast<int (PhKnowledgeBaseResource::*)(
                             const std::string &, const std::string &)>(
                             &PhKnowledgeBaseResource::addText))
      .params({"source", "text"})
      .meta(PhMeta::Description,
            "Adds a text as the pieces of `source`, in place of what it had: "
            "how many.")
      .method(
          "addFile",
          static_cast<int (PhKnowledgeBaseResource::*)(const std::string &)>(
              &PhKnowledgeBaseResource::addFile))
      .params({"path"})
      .meta(PhMeta::Description,
            "Adds a file as a document, under its path: how many pieces.")
      .method("removeSource", &PhKnowledgeBaseResource::removeSource)
      .params({"source"})
      .meta(PhMeta::Description, "Takes out every piece of `source`.");
}
