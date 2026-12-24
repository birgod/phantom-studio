#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

enum class PhFolderFiles : uint8_t { Any, Images, Movies, Sounds };
enum class PhFolderOrder : uint8_t { Name, NewestFirst, OldestFirst };

// The files of a folder, and a pulse for each that comes, changes or goes while
// the graph runs (PhFolderWatch): the pictures visitors leave, the clips a crew
// drops in. One at a step, so that none of many that come at once is missed.
class PH_API PhFolderNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFolderNode();
  ~PhFolderNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);
  PhFolderFiles kind() const;
  void setKind(PhFolderFiles kind);
  // Names with * and ?, separated by semicolons; empty is all of the kind.
  const std::string &pattern() const;
  void setPattern(const std::string &pattern);
  bool subfolders() const;
  void setSubfolders(bool subfolders);
  PhFolderOrder order() const;
  void setOrder(PhFolderOrder order);
  // Whether those there at the start are added one by one too.
  bool existingToo() const;
  void setExistingToo(bool too);

  PhDiagnostic status() const;

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
