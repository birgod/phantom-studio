#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhPictureCompressor;

// When createInternal loads what it made.
enum class PhResourceLoad {
  Now,
  InBackground,
  // On a loading thread, and only while the content held is under the memory
  // budget (PhResourceServer::memoryBudget): a read-ahead, which past the
  // budget would only be let go again. Self-enabled ones load regardless.
  IfRoom,
};

class PH_API PhResourceServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void loadInBackground(const std::string &id, bool ifRoom);
  // Queues an edit for whatever depends on who manages colour, when that is
  // another, or has another configuration, since the last time.
  void followColorManagement();

public:
  PhResourceServer();
  ~PhResourceServer() override;

  PhResourceServer(const PhResourceServer &) = delete;
  PhResourceServer &operator=(const PhResourceServer &) = delete;
  PhResourceServer(PhResourceServer &&) = delete;
  PhResourceServer &operator=(PhResourceServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  // Made, cached under `id` and loaded now (self-enabled ones brought online).
  template <typename T> std::shared_ptr<T> create(const std::string &id) {
    return std::static_pointer_cast<T>(
        createInternal(id, []() -> std::shared_ptr<PhResource> {
          return std::make_shared<T>();
        }));
  }

  // The one already cached under `id`, or `factory`'s, cached and then loaded
  // now or on a loading thread.
  std::shared_ptr<PhResource>
  createInternal(const std::string &id,
                 std::function<std::shared_ptr<PhResource>()> factory,
                 PhResourceLoad when = PhResourceLoad::Now);
  std::shared_ptr<PhResource> create(const std::string &typeName,
                                     const std::string &id);

  // PhResource::requestLoad: load the cached resource `id` on a loading thread
  // (self-enabled ones brought online there too). Now, on this thread, when
  // the server has not started.
  void loadInBackground(const std::string &id);
  // `work` on a loading thread, counted by waitForLoads; now, on this thread,
  // when the server has not started. What a type that loads off the asking
  // thread uses for the rest of its work (an upload, a rebuild).
  void runInBackground(std::function<void()> work);
  // Until no load asked for is still to come or under way, at most `timeout`.
  // True when none is.
  bool waitForLoads(std::chrono::milliseconds timeout);

  // The pictures of models as the GPU takes them.
  PhPictureCompressor &pictureCompressor();

  // Re-read a resource from its source at the next safe point (the engine's
  // update). Thread-safe.
  void queueReload(const std::string &id);
  void queueReload(PhResource &resource);
  // A property of it was edited: PhResource::edited() at the next safe point
  // (phPropertyEdited). Thread-safe; a reload queued as well wins.
  void queueEdited(PhResource &resource);

  // What was queued -- reloads and edits -- on the calling thread, a change of
  // colour management among them.
  void processQueuedReloads();

  // Decoded content in memory, all resources together (contentBytes()).
  size_t contentBytes() const;
  // The most content kept while nothing uses it: the setting
  // (PhResourceSettings), or a quarter of this machine's memory.
  size_t memoryBudget() const;
  // While the content held is over `budget`, let go of what nothing has used
  // for at least `idleFor`, the longest unused first (releaseIfUnused). What
  // is let go is read again when something takes it up. Returns the bytes
  // let go.
  size_t releaseUnused(size_t budget, std::chrono::milliseconds idleFor);
  // releaseUnused against memoryBudget(), at most once a second: the engine
  // calls it every update.
  void keepWithinBudget();

  void destroy(const std::string &id);
  // The id is free for another resource; what holds the one it was keeps it as
  // it is (destroy() empties it).
  void forget(const std::string &id);
  void destroyAll();

  std::shared_ptr<PhResource> findById(const std::string &id) const;
  bool isCreated(const std::string &id) const;

  std::vector<std::string> createdIds() const;
  size_t cacheSize() const;
};
