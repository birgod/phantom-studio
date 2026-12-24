#pragma once

#include <network/PhTcpSocket.hpp>
#include "PhLaserLink.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Ether Dream, as its maker describes it (https://ether-dream.com/protocol):
// commands over TCP, each answered with how the projector is doing; little
// endian. It holds points ahead and plays them at its own pace, and is dark
// when it runs out.
namespace PhEtherDream {

inline constexpr uint16_t Port = 7765;
inline constexpr uint16_t BroadcastPort =
    7654; // it says once a second it is there

enum class Engine : uint8_t { Ready, Warmup, Cooldown, Stopped };
enum class Playback : uint8_t { Idle, Prepared, Playing };

struct Status {
  static constexpr size_t Size = 20;
  Engine engine = Engine::Ready;
  Playback playback = Playback::Idle;
  uint8_t source = 0;
  uint16_t engineFlags = 0;
  uint16_t playbackFlags = 0;
  uint16_t fullness = 0; // points it has ahead
  uint32_t rate = 0;
  uint32_t played = 0;
};

struct Answer {
  static constexpr size_t Size = 2 + Status::Size;
  char answer = 0; // 'a' yes, 'F' no room, 'I' not now, '!' it must stay off
  char command = 0;
  Status status;
};
std::optional<Answer> readAnswer(std::string_view bytes);

struct Hello {
  static constexpr size_t Size = 16 + Status::Size;
  std::string name; // "Ether Dream 1a2b3c", by its address in the network
  uint16_t capacity = 0;
  uint32_t mostRate = 0;
  Status status;
};
std::optional<Hello> readHello(std::string_view bytes);

std::string beginCommand(uint32_t rate);
std::string dataCommand(const std::vector<PhLaserPoint> &points);

// Null with the reason in `why`. Waits for the connection, a second at most.
std::unique_ptr<PhLaserLink> open(const PhEndpoint &to, std::string &why);
// Null when it cannot listen.
std::unique_ptr<PhLaserSearch> search(uint16_t port, std::string &why);

} // namespace PhEtherDream
