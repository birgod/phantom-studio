#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// What is done to lists. A list input takes a list, the numbers of a vector or
// a colour, or a JSON text; a single value is a list of one. An index below 0
// counts from the end.

// Its inputs, "1", "2" ... as a list. One that has nothing is left out.
class PH_API PhMakeListNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMakeListNode();
  ~PhMakeListNode() override;

  int items() const;
  void setItems(int count);

  void process() override;
};

// So many numbers from one on, a step apart.
class PH_API PhNumberRangeNode : public PhGraphNode {
public:
  PhNumberRangeNode();

  void process() override;
};

enum class PhListOperation {
  First,    // the first `count`
  Last,     // the last `count`
  Skip,     // all but the first `count`
  EveryNth, // each `count`th, from the first on
  Rotate,   // moved on by `count`, what falls off the end in front
  Repeat,   // all of it `count` times
  Group,    // lists of `count` each
  Reverse,
  Sort,
  SortDescending,
  Shuffle,
  Unique,  // each value once
  Flatten, // the items of the lists in it
  Compact, // without what is nothing
};

// Another list made of one.
class PH_API PhListNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhListNode();
  ~PhListNode() override;

  PhListOperation operation() const;
  void setOperation(PhListOperation operation);
  // What of each item Sort and Unique go by, as a path in it.
  const std::string &key() const;
  void setKey(const std::string &path);

  void process() override;
};

enum class PhListCombination {
  Join,         // a, then b
  Interleave,   // one of each by turns
  Pair,         // [a, b] of each place, as far as both go
  Union,        // each value that is in either
  Intersection, // each that is in both
  Difference,   // each of a that is not in b
};

// One list of two.
class PH_API PhCombineListsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCombineListsNode();
  ~PhCombineListsNode() override;

  PhListCombination operation() const;
  void setOperation(PhListCombination operation);

  void process() override;
};

enum class PhListEdit {
  Set,    // the item at `index`
  Insert, // before it; at the end when there is none
  Append,
  Remove,
};

// A list with one item another.
class PH_API PhEditListNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEditListNode();
  ~PhEditListNode() override;

  PhListEdit operation() const;
  void setOperation(PhListEdit operation);

  void process() override;
};

// What an index beyond the ends of a list means.
enum class PhListOutside {
  Nothing,
  Clamp, // the item at that end
  Wrap,  // round to the other end
};

// One item of a list.
class PH_API PhListItemNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhListItemNode();
  ~PhListItemNode() override;

  PhListOutside outside() const;
  void setOutside(PhListOutside outside);

  void process() override;
};

// Where in a list a value is, and how often.
class PH_API PhFindInListNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFindInListNode();
  ~PhFindInListNode() override;

  // What of each item is to be the value, as a path in it.
  const std::string &key() const;
  void setKey(const std::string &path);

  void process() override;
};

// How many items a list has, and of its numbers the sum, the mean and so on.
class PH_API PhListStatisticsNode : public PhGraphNode {
public:
  PhListStatisticsNode();

  void process() override;
};

enum class PhListFormulaResult {
  Map,  // what it gives for each item
  Keep, // the items it is true for
};

// A formula worked out for each item: x is the item, i its index, n how many
// there are. Any other name is an input, the same for all of them.
class PH_API PhListFormulaNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhListFormulaNode();
  ~PhListFormulaNode() override;

  const std::string &expression() const;
  void setExpression(const std::string &expression);
  PhListFormulaResult result() const;
  void setResult(PhListFormulaResult result);

  // Whether it can be worked out as it is.
  PhDiagnostic status() const;

  void process() override;

private:
  void syncPins();
};

enum class PhCollect {
  Groups, // `size` values, then the next so many
  Latest, // the last `size`, again with each
};

// A list of the values that come one after another. `full` fires as it has
// `size` of them.
class PH_API PhCollectNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCollectNode();
  ~PhCollectNode() override;

  // 0: as many as come, until `reset`.
  int size() const;
  void setSize(int count);
  PhCollect collect() const;
  void setCollect(PhCollect collect);

  void process() override;

protected:
  void onStart() override;
};

// How often each value has come: which there are, in order, and how many times
// each was there.
class PH_API PhCountValuesNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // Others than this many are not counted.
  static constexpr size_t kMost = 1 << 14;

  PhCountValuesNode();
  ~PhCountValuesNode() override;

  void process() override;

protected:
  void onStart() override;
};
