#pragma once

#include <core/PhRef.hpp>
#include <graph/PhGraphNode.hpp>
#include "PhBrowserPage.hpp"

#include <cstdint>
#include <deque>
#include <future>
#include <memory>
#include <string>

class PhBrowserListener;
class PhWebBrowserResource;

// What the nodes of a page share. A page is open for as long as one of them
// runs with it, whether anything shows it or not.
class PhBrowserNode : public PhGraphNode {
public:
  ~PhBrowserNode() override;

  PhRef<PhWebBrowserResource> page() const;
  void setPage(PhRef<PhWebBrowserResource> page);

protected:
  void onStart() override;
  void onStop() override;

  const std::shared_ptr<PhWebBrowserResource> &held() const { return _held; }
  // `held` is another, or none any more.
  virtual void pageChanged() {}

private:
  void hold(std::shared_ptr<PhWebBrowserResource> page);

  PhRef<PhWebBrowserResource> _page;
  std::shared_ptr<PhWebBrowserResource> _held; // enabled by this node
  bool _runs = false;
};

// Runs JavaScript in a page when triggered. "value" is there as `value`; what
// comes back, waited for if it is a promise, is "result".
// Out: "result", "error", "waiting" (how many are not done), "done" and
// "failed" (exec), one for each time it was triggered.
class PhBrowserScriptNode : public PhBrowserNode {
public:
  PhBrowserScriptNode();

  const std::string &code() const { return _code; }
  void setCode(const std::string &code);

  void process() override;
  bool needsGraphTick() const override { return !_waiting.empty(); }

protected:
  void onStart() override;
  void onStop() override;

private:
  std::string _code = "document.title";
  uint64_t _seen = 0;
  std::deque<std::future<PhBrowserAnswer>> _waiting;
};

// Tells a page a value, which it hears with phantom.on(name, value => ...).
// Sent when it changes, unless sendOnChange is off, and when triggered.
class PhBrowserSendNode : public PhBrowserNode {
public:
  PhBrowserSendNode();

  const std::string &message() const { return _message; }
  void setMessage(const std::string &name);
  bool sendOnChange() const { return _sendOnChange; }
  void setSendOnChange(bool send);
  // Whether a page that comes later is told it too (PhBrowserPage::send).
  bool keep() const { return _keep; }
  void setKeep(bool keep);

  void process() override;

protected:
  void onStart() override;

private:
  std::string _message = "value";
  bool _sendOnChange = true;
  bool _keep = true;
  uint64_t _pulse = 0;
  uint64_t _change = 0;
  // What was sent last, and to which: the asset may have opened another.
  std::weak_ptr<PhBrowserPage> _to;
  std::string _sent;
  bool _any = false;
};

// Fires for each phantom.send(name, value) of a page, one a step so that none
// is lost; with `latest` only the newest, for a value that changes faster than
// the graph steps.
// Out: "name", "value", "waiting", "received" (exec). In a OneShot Graph Scene
// each message starts a run.
class PhBrowserMessageNode : public PhBrowserNode {
public:
  PhBrowserMessageNode();

  const std::string &message() const { return _message; }
  void setMessage(const std::string &name);
  bool latest() const { return _latest; }
  void setLatest(bool latest);

  void process() override;
  bool needsGraphTick() const override { return _listener != nullptr; }
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;
  void onStop() override;
  void pageChanged() override;

private:
  void give(const PhVariant &event);

  std::string _message;
  bool _latest = false;
  std::shared_ptr<PhBrowserListener> _listener;
  std::deque<PhBrowserMessage> _arrived;
};
