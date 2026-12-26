#pragma once

#include <core/PhInboxes.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include "PhMqttPacket.hpp"

#include <memory>
#include <string>
#include <vector>

struct PhMqttFilter;
using PhMqttInboxes =
    PhInboxes<std::shared_ptr<const PhMqttMessage>, PhMqttFilter>;
class PhMqttListener;

// An MQTT broker (Mosquitto, Home Assistant's, a cloud's), as this project
// talks to it: one connection, which every node that names the asset shares.
// It is kept while anything uses it, and made again when it is lost.
//
// Subscriptions follow the listeners: a topic is subscribed to while one
// listens, once however many do.
class PhMqttConnectionResource : public PhDeviceResource {
public:
  struct Impl;

  PhMqttConnectionResource();
  ~PhMqttConnectionResource() override;

  std::string host() const;
  void setHost(const std::string &host);
  // 0: 8883 with TLS, 1883 without.
  int port() const;
  void setPort(int port);
  bool tls() const;
  void setTls(bool tls);
  bool verifyCertificate() const;
  void setVerifyCertificate(bool verify);
  std::string caFile() const;
  void setCaFile(const std::string &path);
  std::string user() const;
  void setUser(const std::string &user);
  std::string credential() const;
  void setCredential(const std::string &credential);
  std::string clientId() const;
  void setClientId(const std::string &id);
  bool keepSession() const;
  void setKeepSession(bool keep);
  int keepAlive() const;
  void setKeepAlive(int seconds);
  std::string willTopic() const;
  void setWillTopic(const std::string &topic);
  std::string willPayload() const;
  void setWillPayload(const std::string &payload);
  std::string onlinePayload() const;
  void setOnlinePayload(const std::string &payload);
  bool willRetain() const;
  void setWillRetain(bool retain);

  // Hands it to be sent; empty when it was, else why not. With QoS 0 it needs
  // the connection. With QoS 1 it waits for one, and is sent until the broker
  // says it has it, as long as the asset is in use. Any thread; never waits.
  std::string send(const PhMqttMessage &message);
  // For scripts and the MCP tools. False when it was not taken.
  bool publish(const std::string &topic, const std::string &payload, int qos,
               bool retain);

  // What comes for `filter` ("home/+/temperature"), kept in the listener until
  // taken. Any thread.
  std::unique_ptr<PhMqttListener> listen(const std::string &filter, int qos);
  // Why `filter` brings nothing: malformed, or refused by the broker. Empty
  // when there is no such reason.
  std::string filterError(const std::string &filter) const;

  // Rises with each connection that is made; 0 while there is none. What was
  // retained may be gone with another: a broker need not keep it for good.
  uint64_t connectionNumber() const;
  // Whether it is about to be made again, by a setting or reconnect(): what is
  // asked of the broker now may never be answered.
  bool isReconnecting() const;
  // Where others can tell whether this program is connected, for one that has
  // something there of its own to be told of: willTopic, or `topic` (which the
  // first to ask decides, and which connects again) when none is given. No
  // topic when the settings are such that it cannot be told.
  struct Presence {
    std::string topic;
    std::string online;
    std::string offline;
    bool operator==(const Presence &) const = default;
  };
  Presence keepPresence(const std::string &topic);

  // Tries again at once, also after the login was refused.
  void reconnect();

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
  void onEnable() override;
  void onDisable() override;

private:
  std::shared_ptr<Impl> _impl;
};

class PhMqttListener {
public:
  PhMqttListener(std::shared_ptr<PhMqttConnectionResource::Impl> impl,
                 const std::string &filter, int qos);
  ~PhMqttListener();
  PhMqttListener(const PhMqttListener &) = delete;
  PhMqttListener &operator=(const PhMqttListener &) = delete;

  // What arrived since taken last, oldest first. Any thread.
  std::vector<std::shared_ptr<const PhMqttMessage>> take();

private:
  std::shared_ptr<PhMqttConnectionResource::Impl> _impl;
  std::shared_ptr<PhMqttInboxes::Inbox> _inbox;
};
