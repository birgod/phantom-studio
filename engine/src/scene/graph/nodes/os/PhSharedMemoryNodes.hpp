#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Puts the bytes on `data` in a block of shared memory other programs on this
// machine open by `name` (PhSharedMemory): each time they change, or when
// `write` fires. With `header`, as a message a reader can tell is new and
// whole (PhSharedMemory::writeMessage); without, the bytes as they are from
// the start of the block, and a reader has to know the rest.
class PH_API PhSharedMemoryWriteNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSharedMemoryWriteNode();
  ~PhSharedMemoryWriteNode() override;

  const std::string &getMemoryName() const;
  void setMemoryName(const std::string &name);
  int getSize() const;
  void setSize(int bytes);
  bool getHeader() const;
  void setHeader(bool header);

  void onStart() override;
  void onStop() override;
  void process() override;
};

// Reads what a Shared Memory Write (here or in another program written the
// same way) puts in the block by `name`: each new message on `data`, with
// `received`. Opens it when it is there, so the writer may start later.
class PH_API PhSharedMemoryReadNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSharedMemoryReadNode();
  ~PhSharedMemoryReadNode() override;

  const std::string &getMemoryName() const;
  void setMemoryName(const std::string &name);

  void onStart() override;
  void onStop() override;
  void process() override;
};
