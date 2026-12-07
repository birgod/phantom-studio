#pragma once

#include "core/PhInboxes.hpp"
#include "core/PhSignal.hpp"
#include "network/PhWebhook.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>
#include <vector>

// Who answers a delivery.
enum class PhWebhookReply {
  // 200 as soon as it is checked and taken: what a sender that times out in
  // seconds (GitHub 10 s, Slack 3 s) wants.
  Immediately,
  // The graph, with Webhook Receive's reply; 504 past replyTimeout.
  FromGraph,
};

class PhWebhookListener;

// An HTTP endpoint other services call when something happens (a GitHub push,
// a payment, the end of an n8n workflow), as a project asset. It serves its
// path while something uses it, checks each request as its scheme says,
// answers a scheme's handshake itself, drops a delivery it has seen (a resend)
// and hands the rest to whoever listens. Assets on the same address and port
// share one server.
//
// The secret is not here: `credential` names one, which this machine's
// settings or the launch give (phSecret).
class PH_API PhWebhookReceiverResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhWebhookReceiverResource();
  ~PhWebhookReceiverResource() override;

  std::string getAddress() const;
  void setAddress(const std::string &address);
  int getPort() const;
  void setPort(int port);
  std::string getPath() const;
  void setPath(const std::string &path);
  std::vector<std::string> getMethods() const;
  void setMethods(const std::vector<std::string> &methods);
  PhWebhookScheme getScheme() const;
  void setScheme(PhWebhookScheme scheme);
  std::string getCredential() const;
  void setCredential(const std::string &credential);
  std::string getTokenHeader() const;
  void setTokenHeader(const std::string &header);
  std::string getSignatureHeader() const;
  void setSignatureHeader(const std::string &header);
  PhHmacAlgorithm getAlgorithm() const;
  void setAlgorithm(PhHmacAlgorithm algorithm);
  PhDigestEncoding getEncoding() const;
  void setEncoding(PhDigestEncoding encoding);
  std::string getPrefix() const;
  void setPrefix(const std::string &prefix);
  std::string getIdHeader() const;
  void setIdHeader(const std::string &header);
  std::string getEventHeader() const;
  void setEventHeader(const std::string &header);
  // Seconds.
  int getTolerance() const;
  void setTolerance(int seconds);
  PhWebhookReply getReply() const;
  void setReply(PhWebhookReply reply);
  double getReplyTimeout() const;
  void setReplyTimeout(double seconds);
  int getQueueLimit() const;
  void setQueueLimit(int deliveries);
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

  // Where to send to: publicUrl's, or this machine's.
  std::string url() const;
  // The last deliveries, refused ones too (with why), as a JSON array, newest
  // last: what came, to write a JSON Get path for.
  std::string recent() const;

  // Each delivery whose event is among `events` (all, when empty), kept in
  // the listener until taken; taking stops when it goes. Any thread.
  std::unique_ptr<PhWebhookListener> listen(std::vector<std::string> events);

  // Each delivery taken, on the main thread: for scripts and the MCP tools,
  // which do not take them. ⚠️Listening here keeps nothing in use.
  PhSignal<PhWebhookDelivery> &received();

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
};

// The answer a FromGraph delivery waits for. The first answer is the one sent.
class PH_API PhWebhookPendingReply {
public:
  struct State;
  explicit PhWebhookPendingReply(std::shared_ptr<State> state);

  // False when it was answered already, or gave up waiting.
  bool answer(int status, std::string body, std::string contentType);
  bool isOpen() const;

private:
  std::shared_ptr<State> _state;
};

struct PhWebhookTaken {
  PhWebhookDelivery delivery;
  // Null unless the asset replies FromGraph.
  std::shared_ptr<PhWebhookPendingReply> reply;
};

// By the events each listener wants (all when empty).
using PhWebhookInboxes = PhInboxes<PhWebhookTaken, std::vector<std::string>>;

class PH_API PhWebhookListener {
public:
  using Taken = PhWebhookTaken;

  PhWebhookListener(std::shared_ptr<PhWebhookReceiverResource::Impl> impl,
                    std::shared_ptr<PhWebhookInboxes::Inbox> inbox);
  ~PhWebhookListener();
  PhWebhookListener(const PhWebhookListener &) = delete;
  PhWebhookListener &operator=(const PhWebhookListener &) = delete;

  // What arrived since taken last, oldest first. Any thread.
  std::vector<Taken> take();

private:
  std::shared_ptr<PhWebhookReceiverResource::Impl> _impl;
  std::shared_ptr<PhWebhookInboxes::Inbox> _inbox;
};
