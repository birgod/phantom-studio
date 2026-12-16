#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

class PhWebPageResource;

// Fires for each form sent at the Web Page `page`, which it serves as a form
// of `fields`: a line each, "name* (type) = default: Label" -- * for one that
// must be filled in; types text, paragraph, number, bool, email, password,
// date, file, and choice (its default a list: = ["S", "M", "L"]). Each comes
// out on a pin of its name, a file as where it was saved; "data" is all of
// them, "files" what each file was. The sender waits for "reply", whose
// "response" is the page shown after; without one, `doneMessage`.
//
// In a workflow (PerEvent) each form sent is a run of its own.
class PH_API PhFormTriggerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFormTriggerNode();
  ~PhFormTriggerNode() override;

  PhRef<PhWebPageResource> page() const;
  void setPage(PhRef<PhWebPageResource> page);
  const std::string &title() const;
  void setTitle(const std::string &title);
  const std::string &description() const;
  void setDescription(const std::string &description);
  const std::vector<std::string> &fields() const;
  void setFields(const std::vector<std::string> &fields);
  const std::string &submitLabel() const;
  void setSubmitLabel(const std::string &label);
  const std::string &doneMessage() const;
  void setDoneMessage(const std::string &message);

  void process() override;
  bool needsGraphTick() const override;
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void give(const PhVariant &event);
  bool replyWired() const;
};
