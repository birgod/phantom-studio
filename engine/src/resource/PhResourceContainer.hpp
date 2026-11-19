#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhResourceServer;

/**
 * Base resource for assets that own named subresources.
 *
 * A container is still a resource itself, but it can expose stable local IDs
 * for embedded resources imported from a single file or generated as one unit.
 */
class PH_API PhResourceContainer : public PhResource {
public:
  struct Entry {
    std::string id;
    std::string name;
    std::string typeName;
    std::shared_ptr<PhResource> resource;
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhResourceContainer();
  ~PhResourceContainer() override;

  PhResourceContainer(const PhResourceContainer &) = delete;
  PhResourceContainer &operator=(const PhResourceContainer &) = delete;
  PhResourceContainer(PhResourceContainer &&) = delete;
  PhResourceContainer &operator=(PhResourceContainer &&) = delete;

  bool addResource(const std::string &id, const std::string &name,
                   const std::string &typeName,
                   std::shared_ptr<PhResource> resource);
  std::shared_ptr<PhResource> getResource(const std::string &id) const;
  const Entry *getResourceEntry(const std::string &id) const;
  const std::vector<Entry> &getResourceEntries() const;
  size_t getResourceCount() const;
  void clearResources();

  // Register every subresource into the ResourceServer under a stable global
  // id ("<containerId>#<localId>"), so they become first-class resources:
  // resolvable via getById, listable as reference candidates, and serialized by
  // id like any other resource. Sets each subresource's own id to the global
  // id.
  void publishInto(PhResourceServer &rs) const;

  // Whether a subresource whose content was let go (releaseIfUnused) can have
  // it put back from this container's source. Default false.
  virtual bool canRefillContent() const { return false; }
  // Put back the content of every subresource that let its own go, reading
  // the source once for all of them. Called from such a subresource's load,
  // on whichever thread loads it.
  virtual void refillContent() {}
  // The container `resource` was published from ("<container>#<local>"), when
  // the resource server holds it.
  static std::shared_ptr<PhResourceContainer>
  ownerOf(const PhResource &resource);
};
