#pragma once

#include "core/PhInboxes.hpp"
#include "core/PhRef.hpp"
#include "core/PhSignal.hpp"
#include "network/PhMimeMessage.hpp"
#include "network/PhSmtpClient.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// A mail service whose IMAP settings are known.
enum class PhMailboxPreset {
  Custom,
  Gmail,
  Outlook,
  ICloud,
  Yahoo,
};

// Which messages it takes.
enum class PhMailTake {
  // Those not read yet, the ones that came while it was stopped too: for an
  // account of its own, as taking them marks them read (afterTaking).
  Unseen,
  // Those that arrive while it is in use, the mailbox left as it is.
  New,
};

// What becomes of a message once taken.
enum class PhMailAfterTaking {
  MarkSeen,
  // To moveTo, made when missing.
  Move,
  Leave,
};

// One message a mailbox took.
struct PH_API PhReceivedMail {
  PhMailMessage message;
  std::string folder;
  uint32_t uid = 0;
  // Its size on the server.
  uint64_t size = 0;
  // Larger than maxSize: its header alone was read.
  bool truncated = false;
  // Where each attachment was saved, in order; empty for one not saved.
  std::vector<std::string> savedAs;
  // The mailbox's server vouches for its sender (phMailAuthenticated).
  bool authenticated = false;

  // As phMailJson, with folder, uid, size, truncated, authenticated and each
  // attachment's path.
  std::string json(size_t textLimit = std::string::npos) const;
};

// Which of what a mailbox takes a listener wants.
struct PhMailFilter {
  // Senders, as allowedRecipients names them ("*@example.com"); all when
  // empty.
  std::vector<std::string> from;
  // Part of the subject, any case; all when empty.
  std::string subjectContains;

  bool wants(const PhReceivedMail &mail) const;
};

class PhMailListener;
class PhOAuth2Resource;
using PhMailInboxes =
    PhInboxes<std::shared_ptr<const PhReceivedMail>, PhMailFilter>;

// A mailbox on an IMAP server, as a project asset: while something uses it,
// it watches a folder (IDLE where the server has it, else every
// pollInterval) and hands each message it takes to whoever listens, then
// marks it read, moves it or leaves it. Attachments are saved to
// saveAttachments when given.
//
// ⚠️What arrives is not to be trusted: anyone can write any From.
// allowedSenders keeps others out, and `authenticated` says whether the
// server vouched for the sender.
//
// No secret is here: `credential` names it.
class PH_API PhMailboxResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhMailboxResource();
  ~PhMailboxResource() override;

  PhMailboxPreset getPreset() const;
  void setPreset(PhMailboxPreset preset);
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
  std::string getFolder() const;
  void setFolder(const std::string &folder);
  PhMailTake getTake() const;
  void setTake(PhMailTake take);
  PhMailAfterTaking getAfterTaking() const;
  void setAfterTaking(PhMailAfterTaking after);
  std::string getMoveTo() const;
  void setMoveTo(const std::string &folder);
  double getPollInterval() const;
  void setPollInterval(double seconds);
  int getMaxSize() const;
  void setMaxSize(int bytes);
  std::string getSaveAttachments() const;
  void setSaveAttachments(const std::string &folder);
  std::vector<std::string> getAllowedSenders() const;
  void setAllowedSenders(const std::vector<std::string> &patterns);
  int getQueueLimit() const;
  void setQueueLimit(int messages);
  double getTimeout() const;
  void setTimeout(double seconds);

  // The last messages it took, and those it let be (with why), as a JSON
  // array, newest last; their text cut to 4 KiB.
  std::string recent() const;
  // Logs in and opens the folder on a connection of its own, and says how
  // it went (JSON: ok, error, messages, unseen). It tries a login again
  // that was refused.
  std::string test();

  // What it takes that `filter` wants, kept in the listener until taken;
  // taking stops when it goes. Any thread.
  std::unique_ptr<PhMailListener> listen(PhMailFilter filter);

  // Each message taken, on the main thread: for scripts and the MCP tools.
  // ⚠️Listening here keeps nothing in use.
  PhSignal<PhReceivedMail> &received();

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
  void onDisable() override;
};

class PH_API PhMailListener {
public:
  PhMailListener(std::shared_ptr<PhMailboxResource::Impl> impl,
                 std::shared_ptr<PhMailInboxes::Inbox> inbox);
  ~PhMailListener();
  PhMailListener(const PhMailListener &) = delete;
  PhMailListener &operator=(const PhMailListener &) = delete;

  // What arrived since taken last, oldest first. Any thread.
  std::vector<std::shared_ptr<const PhReceivedMail>> take();

private:
  std::shared_ptr<PhMailboxResource::Impl> _impl;
  std::shared_ptr<PhMailInboxes::Inbox> _inbox;
};
