#pragma once

#include "network/PhHttpServer.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

class PhHttpPendingReply;
class PhWebPageListener;

// What someone sent to a Web Page.
struct PhWebPageSubmission {
  // A form's fields, or a JSON object's members (text as it is, anything else
  // as JSON).
  std::map<std::string, std::string> fields;
  // A form's files.
  std::vector<PhHttpServer::FormPart> files;
  // Sent as JSON (the chat page, a program), not by a browser's form: what
  // it is answered with.
  bool json = false;
  // Who: the peer, or the first X-Forwarded-For behind a proxy it trusts.
  std::string from;
};

struct PhWebPageTaken {
  PhWebPageSubmission submission;
  // What the sender waits for.
  std::shared_ptr<PhHttpPendingReply> reply;
};

// A page people use, served for a workflow while it listens: a chat (Chat
// Trigger) or a form (Form Trigger), which also give the page itself. What is
// sent to it waits for the workflow's answer. Assets on the same address and
// port share one server, with Webhook Receivers too.
//
// With no password it listens only on this machine (127.0.0.1); reachable
// from others, it asks for the one `credential` names (HTTP Basic).
class PH_API PhWebPageResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhWebPageResource();
  ~PhWebPageResource() override;

  std::string getAddress() const;
  void setAddress(const std::string &address);
  int getPort() const;
  void setPort(int port);
  std::string getPath() const;
  void setPath(const std::string &path);
  std::string getUser() const;
  void setUser(const std::string &user);
  std::string getCredential() const;
  void setCredential(const std::string &credential);
  double getReplyTimeout() const;
  void setReplyTimeout(double seconds);
  std::string getTlsCertificate() const;
  void setTlsCertificate(const std::string &file);
  std::string getTlsKey() const;
  void setTlsKey(const std::string &file);
  std::string getPublicUrl() const;
  void setPublicUrl(const std::string &url);
  bool getTrustProxy() const;
  void setTrustProxy(bool trust);
  int getMaxBodySize() const;
  void setMaxBodySize(int bytes);

  // Where to open it: publicUrl's, or this machine's.
  std::string url() const;

  // While held, the page is `html` and what is sent to it is kept for the
  // listener; of several, the last to listen is served. Any thread.
  std::unique_ptr<PhWebPageListener> listen(std::string html);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
};

class PH_API PhWebPageListener {
public:
  struct Inbox;
  PhWebPageListener(std::shared_ptr<PhWebPageResource::Impl> impl,
                    std::shared_ptr<Inbox> inbox);
  ~PhWebPageListener();
  PhWebPageListener(const PhWebPageListener &) = delete;
  PhWebPageListener &operator=(const PhWebPageListener &) = delete;

  // The page, from now on (its title changed).
  void setPage(std::string html);
  // What was sent since taken last, oldest first. Any thread.
  std::vector<PhWebPageTaken> take();

private:
  std::shared_ptr<PhWebPageResource::Impl> _impl;
  std::shared_ptr<Inbox> _inbox;
};
