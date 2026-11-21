#pragma once

#include "PhAmf0.hpp"

#include <network/PhTcpSocket.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// One RTMP connection over a blocking TCP socket, either end: the simple
// handshake, the chunk stream (both directions), and the protocol control
// messages -- chunk size, acknowledgements, pings -- handled where they
// arrive, so callers only ever see commands, data and media.
//
// Writes are serialized (any thread); reads belong to one thread.
class PhRtmpConnection {
public:
  enum MessageType : uint8_t {
    SetChunkSize = 1,
    Abort = 2,
    Acknowledgement = 3,
    UserControl = 4,
    WindowAckSize = 5,
    SetPeerBandwidth = 6,
    Audio = 8,
    Video = 9,
    DataAmf3 = 15,
    CommandAmf3 = 17,
    DataAmf0 = 18,
    CommandAmf0 = 20,
  };

  // Chunk stream ids this side writes on.
  static constexpr uint32_t kControlChunk = 2;
  static constexpr uint32_t kCommandChunk = 3;
  static constexpr uint32_t kAudioChunk = 4;
  static constexpr uint32_t kVideoChunk = 6;

  struct Message {
    uint8_t type = 0;
    uint32_t streamId = 0;
    uint32_t timestamp = 0; // ms
    std::vector<uint8_t> payload;
  };

  explicit PhRtmpConnection(std::unique_ptr<PhTcpSocket> socket);
  ~PhRtmpConnection();

  bool clientHandshake();
  bool serverHandshake();

  // A message of any size; split into chunks of the current outgoing size.
  bool send(uint32_t chunkStream, uint8_t type, uint32_t streamId, uint32_t timestamp,
            const uint8_t *data, size_t size);
  bool sendCommand(uint32_t streamId, const std::vector<PhAmf0> &values,
                   uint8_t type = CommandAmf0);
  bool setChunkSize(uint32_t size);
  bool sendControl(uint8_t type, const std::vector<uint8_t> &payload);

  // The next message that is not protocol control. False at the end of the
  // connection or on a protocol error.
  bool read(Message &out);

  // Unblocks a read in progress on another thread.
  void shutdown();
  std::string peer() const;

private:
  struct InChunkStream {
    uint32_t timestamp = 0;
    uint32_t delta = 0;
    uint32_t length = 0;
    uint8_t type = 0;
    uint32_t streamId = 0;
    bool extended = false;
    std::vector<uint8_t> payload;
  };

  bool readExact(void *out, size_t size);
  bool readChunk(Message &out, bool &complete);
  bool handleControl(const Message &message);

  std::unique_ptr<PhTcpSocket> _socket;
  std::mutex _writeMutex;
  uint32_t _outChunkSize = 128;
  uint32_t _inChunkSize = 128;
  std::map<uint32_t, InChunkStream> _in;
  uint64_t _received = 0;
  uint64_t _lastAck = 0;
  uint32_t _ackWindow = 0;
};
