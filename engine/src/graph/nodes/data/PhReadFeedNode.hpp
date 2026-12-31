#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// The entries of a news feed (RSS 0.9 to 2.0, Atom), from its text: what an
// HTTP Request answers, or a file. Inputs: "text". Outputs: "items", a list
// with an object for each entry, in the feed's order; "count"; "title", the
// feed's own.
//
// An entry has only what the feed says of it: "title" and "text", plain, with
// the lines a page would have; "link"; "author"; "date", as local time
// ("2026-06-19T12:30:00") and "time", as a Unix timestamp; "picture", the
// address of one; "id", which stays when the rest is changed.
//
// What is no feed leaves everything as it was: a sign keeps its news while the
// network is away.
class PH_API PhReadFeedNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhReadFeedNode();
  ~PhReadFeedNode() override;

  PhDiagnostic status() const;

  void process() override;

protected:
  void onStart() override;
};
