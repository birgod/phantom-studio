#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PhMailSenderResource;

// Sends a mail through a Mail Sender when triggered: to, subject, text and
// html from its inputs, an image attached as a JPEG or PNG, and files
// (attachments: paths, a JSON array or one per line). Given a received
// mail's JSON (inReplyTo), it answers it: to its sender, "Re: " its subject,
// in its thread, where to and subject are not wired. It does not wait: what
// is sent goes in order on the asset's thread. Outputs: "error", "messageId"
// (the last sent), "waiting" (sent, not answered yet), "done" / "failed"
// (exec, one per outcome).
class PH_API PhSendMailNode : public PhGraphNode {
public:
  enum class ImageFormat { Jpeg, Png };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSendMailNode();
  ~PhSendMailNode() override;

  PhRef<PhMailSenderResource> mailer() const;
  void setMailer(PhRef<PhMailSenderResource> mailer);
  ImageFormat imageFormat() const;
  void setImageFormat(ImageFormat format);
  const std::string &imageName() const;
  void setImageName(const std::string &name);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
};
