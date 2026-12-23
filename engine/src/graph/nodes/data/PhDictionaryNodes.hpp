#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// What is done to dictionaries: values by their names, an object in JSON. A
// dictionary input takes one, or a text that is one.

// Its inputs as a dictionary, each by its name. One that has nothing is left
// out.
class PH_API PhMakeDictionaryNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMakeDictionaryNode();
  ~PhMakeDictionaryNode() override;

  // A line for each, as a Graph Input declares its own ("speed (number) = 1").
  const std::vector<std::string> &members() const;
  void setMembers(const std::vector<std::string> &lines);

  void process() override;
};

// The members of a dictionary, each at an output of its name.
class PH_API PhDictionaryMembersNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDictionaryMembersNode();
  ~PhDictionaryMembersNode() override;

  const std::vector<std::string> &members() const;
  void setMembers(const std::vector<std::string> &lines);

  void process() override;
};

enum class PhJsonEdit {
  Set,
  Append, // to the list there
  Remove,
};

// A json value with what is at a path another: what JSON Get reads.
class PH_API PhJsonSetNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhJsonSetNode();
  ~PhJsonSetNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);
  PhJsonEdit operation() const;
  void setOperation(PhJsonEdit operation);

  void process() override;
};

// One dictionary of two: what both have is as `b` has it.
class PH_API PhMergeDictionariesNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMergeDictionariesNode();
  ~PhMergeDictionariesNode() override;

  // Dictionaries both have by one name are merged too, not replaced.
  bool deep() const;
  void setDeep(bool deep);

  void process() override;
};

// The names in a dictionary and its values, as lists of one order.
class PH_API PhDictionaryToListsNode : public PhGraphNode {
public:
  PhDictionaryToListsNode();

  void process() override;
};

// And back.
class PH_API PhListsToDictionaryNode : public PhGraphNode {
public:
  PhListsToDictionaryNode();

  void process() override;
};
