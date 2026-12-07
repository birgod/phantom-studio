#pragma once

#include "core/PhRef.hpp"
#include "network/PhMimeMessage.hpp"
#include "network/PhSmtpClient.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhOAuth2Resource;

// A mail service whose SMTP settings are known, so only the user and the
// secret are asked for. Custom gives them by hand (Amazon SES, a company's
// server, a test server on this machine).
enum class PhMailPreset {
  Custom,
  Gmail,
  Outlook,
  ICloud,
  Yahoo,
  SendGrid,
  Resend,
  Mailgun,
  Postmark,
};

struct PhMailOutcome {
  bool ok = false;
  // The server's last reply code; 0 when none came.
  int code = 0;
  std::string reply;
  std::string error;
  // Recipients the server refused while it took the message for the rest.
  std::vector<std::string> refused;
  int attempts = 0;
  std::string messageId;
};

// An SMTP server to send mail through, as a project asset: a mail service
// (Gmail with an app password, SendGrid with an API key) or any server.
// What is sent goes out in order on the asset's thread over one connection,
// kept while there is more to send; one the server did not take for now
// (4xx, no connection) is sent again later. Never more than maxPerMinute and
// maxPerHour go out: past them what is sent waits, so a wiring that triggers
// every frame cannot get the account stopped. The queue is in memory.
//
// No secret is here: `credential` names it (a password, an app password, an
// API key).
class PH_API PhMailSenderResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhMailSenderResource();
  ~PhMailSenderResource() override;

  PhMailPreset getPreset() const;
  void setPreset(PhMailPreset preset);
  std::string getHost() const;
  void setHost(const std::string &host);
  int getPort() const;
  void setPort(int port);
  PhMailSecurity getSecurity() const;
  void setSecurity(PhMailSecurity security);
  bool getVerifyCertificate() const;
  void setVerifyCertificate(bool verify);
  std::string getUser() const;
  void setUser(const std::string &user);
  std::string getCredential() const;
  void setCredential(const std::string &credential);
  PhRef<PhOAuth2Resource> getOAuth() const;
  void setOAuth(PhRef<PhOAuth2Resource> oauth);
  std::string getFrom() const;
  void setFrom(const std::string &from);
  std::string getReplyTo() const;
  void setReplyTo(const std::string &replyTo);
  std::vector<std::string> getAllowedRecipients() const;
  void setAllowedRecipients(const std::vector<std::string> &patterns);
  int getMaxPerMinute() const;
  void setMaxPerMinute(int messages);
  int getMaxPerHour() const;
  void setMaxPerHour(int messages);
  double getTimeout() const;
  void setTimeout(double seconds);
  int getRetries() const;
  void setRetries(int retries);
  double getRetryDelay() const;
  void setRetryDelay(double seconds);
  int getQueueLimit() const;
  void setQueueLimit(int messages);

  // Sends `message`: its from and replyTo are the asset's when it has none.
  // Any thread. Fails at once when nothing uses the asset (a caller that is
  // not a property holds it enabled), when a recipient is not an address or
  // not allowed, or when the asset cannot log in.
  std::future<PhMailOutcome> submit(PhMailMessage message);

  // A file to attach, from the project or the user's folder
  // (assets://, project://, user://). nullopt with `why` for any other.
  static std::optional<PhMailAttachment> attachmentFrom(const std::string &path,
                                                        std::string &why);

  // For scripts and the MCP tools: sends and waits for the outcome, holding
  // the asset in use meanwhile; JSON out ({ok, code, reply, error, refused,
  // messageId}).
  std::string send(const std::string &to, const std::string &subject,
                   const std::string &text);
  std::string sendMessage(const std::string &json);
  // A test message to its own from address: the status button. It tries a
  // login again that was refused.
  std::string test();

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
  void onEnable() override;
  void onDisable() override;
};
