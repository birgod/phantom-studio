#pragma once

#include "ai/PhVectorIndex.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhDatabaseResource;

// A knowledge base for retrieval (RAG), as an asset: documents cut into
// pieces, each embedded by the AI provider it names, kept in its file (the
// asset source) or in a table of a Database asset.
//
// `sources` are the files and folders it reads -- text, Markdown, HTML and
// what document codecs plugins add (PDF) -- kept up to date on a thread of its
// own as it loads and when asked (update): a file added or changed is read
// again, one gone from a folder is taken out. A source that is not there at
// all keeps what it gave, so a runtime shipped without the documents still
// answers from them. Pieces from a file are "<path>@<fingerprint>#<n>", so the
// index alone says what is up to date, with a database shared with others too.
//
// What a workflow adds (addText) is "<source>#<n>", left alone by update.
class PH_API PhKnowledgeBaseResource : public PhResource {
private:
  struct Impl;
  std::shared_ptr<Impl> _impl;

public:
  PhKnowledgeBaseResource();
  ~PhKnowledgeBaseResource() override;

  // Asset source (the persisted index file). Loaded lazily in onLoad().
  bool loadSource(const std::string &path) override;

  // Embedding provider name ("" = first embedding-capable provider).
  std::string provider() const;
  void setProvider(const std::string &provider);

  PhRef<PhDatabaseResource> database() const;
  void setDatabase(PhRef<PhDatabaseResource> database);
  std::string table() const;
  void setTable(const std::string &table);

  std::vector<std::string> sources() const;
  void setSources(const std::vector<std::string> &sources);
  // Characters.
  int chunkSize() const;
  void setChunkSize(int characters);
  int chunkOverlap() const;
  void setChunkOverlap(int characters);

  // Reads what changed in `sources`, on a thread of its own; status says how
  // far it is. Asked while it reads, it starts over once the file it is on is
  // done.
  void update();
  // Every piece from the sources taken out, and all read again.
  void rebuild();
  bool isUpdating() const;
  PhDiagnostic getStatus() const;

  // `text` as the pieces of `source` (a mail's subject, a URL), cut as the
  // sources are, in place of what the source had. How many; 0 with the reason
  // in `error`. Blocking (it embeds); any thread.
  int addText(const std::string &source, const std::string &text,
              std::string &error);
  int addText(const std::string &source, const std::string &text);
  // A file read as a document, under its own path.
  int addFile(const std::string &path, std::string &error);
  int addFile(const std::string &path);
  void removeSource(const std::string &source);

  // One record as it is, uncut. False when no embedder is available or the
  // embedding is empty.
  bool addDocument(const std::string &id, const std::string &text);

  // Embed the query and return the top-k nearest pieces.
  std::vector<PhVectorMatch> retrieve(const std::string &query, size_t k);

  size_t documentCount() const;

  // Persist the index back to the source path (or an explicit path).
  bool save() const;
  bool saveAs(const std::string &path) const;

protected:
  void onLoad() override;
  void onUnload() override;
};
