#include <core/PhImage.hpp>
#include <device/actuator/PhActuator.hpp>
#include <device/sensor/PhSensors.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpListener.hpp>
#include <network/PhTcpSocket.hpp>
#include <network/PhWebSocket.hpp>
#include <serialization/PhArchive.hpp>
#include "PhAxisAuth.hpp"
#include "PhAxisCameraResource.hpp"
#include "PhAxisClient.hpp"
#include "PhAxisEvents.hpp"
#include "PhAxisMjpeg.hpp"
#include "PhAxisOptics.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// No camera is needed: the hashes against their RFCs' own examples, and a
// fake camera that challenges and streams as VAPIX does.

// ── Authentication ─────────────────────────────────────────────────────────

TEST(PhAxisAuth, Md5IsRfc1321s) {
  EXPECT_EQ(phAxisMd5Hex(""), "d41d8cd98f00b204e9800998ecf8427e");
  EXPECT_EQ(phAxisMd5Hex("abc"), "900150983cd24fb0d6963f7d28e17f72");
  EXPECT_EQ(phAxisMd5Hex("message digest"), "f96b697d7cb7938d525a2f31aaf161d0");
  EXPECT_EQ(phAxisMd5Hex("12345678901234567890123456789012345678901234567890"
                         "123456789012345678901234567890"),
            "57edf4a22be3c955ac49da2e2107b67a");
}

TEST(PhAxisAuth, Base64IsRfc4648s) {
  EXPECT_EQ(phAxisBase64(""), "");
  EXPECT_EQ(phAxisBase64("f"), "Zg==");
  EXPECT_EQ(phAxisBase64("fo"), "Zm8=");
  EXPECT_EQ(phAxisBase64("foo"), "Zm9v");
  EXPECT_EQ(phAxisBase64("foobar"), "Zm9vYmFy");
}

// RFC 2617's own example, answered as it answers it.
TEST(PhAxisAuth, DigestAnswersRfc2617sExample) {
  const auto challenge = phAxisParseChallenge(
      R"(Digest realm="testrealm@host.com", qop="auth,auth-int", )"
      R"(nonce="dcd98b7102dd2f0e8b11d0f600bfb0c093", )"
      R"(opaque="5ccc069c403ebaf9f0171e9517f40e41")");
  ASSERT_TRUE(challenge);
  EXPECT_TRUE(challenge->digest());
  EXPECT_EQ(challenge->params.at("realm"), "testrealm@host.com");
  EXPECT_EQ(challenge->params.at("qop"), "auth,auth-int");
  EXPECT_EQ(phAxisUnanswerable(*challenge), "");
  const std::string header =
      phAxisAuthorization(*challenge, "Mufasa", "Circle Of Life", "GET",
                          "/dir/index.html", 1, "0a4f113b");
  EXPECT_NE(header.find(R"(response="6629fae49393a05397450978507c4ef1")"),
            std::string::npos)
      << header;
  EXPECT_NE(header.find("nc=00000001"), std::string::npos);
  EXPECT_NE(header.find(R"(opaque="5ccc069c403ebaf9f0171e9517f40e41")"),
            std::string::npos);
}

TEST(PhAxisAuth, BasicAndWhatCannotBeAnswered) {
  const auto basic = phAxisParseChallenge(R"(Basic realm="AXIS_ACCC8E")");
  ASSERT_TRUE(basic);
  EXPECT_TRUE(basic->basic());
  EXPECT_EQ(
      phAxisAuthorization(*basic, "Aladdin", "open sesame", "GET", "/", 1, ""),
      "Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ==");
  const auto sha = phAxisParseChallenge(
      R"(Digest realm="x", nonce="n", algorithm=SHA-256, qop="auth")");
  ASSERT_TRUE(sha);
  EXPECT_NE(phAxisUnanswerable(*sha), "");
  EXPECT_FALSE(phAxisParseChallenge(R"(Bearer realm="x")"));
}

// ── Motion JPEG ────────────────────────────────────────────────────────────

namespace {

std::string pictureBytes(int i) {
  std::string jpeg = "\xff\xd8picture " + std::to_string(i);
  jpeg += std::string(static_cast<size_t>(i * 37 % 200), 'a' + i);
  return jpeg + "\xff\xd9";
}

std::string multipart(const std::vector<std::string> &pictures, bool sized) {
  std::string out;
  for (const std::string &p : pictures) {
    out += "--myboundary\r\nContent-Type: image/jpeg\r\n";
    if (sized)
      out += "Content-Length: " + std::to_string(p.size()) + "\r\n";
    out += "\r\n" + p + "\r\n";
  }
  return out;
}

} // namespace

// However the network cuts the stream, each picture comes out whole, with
// its length or without.
TEST(PhAxisMjpegParser, FindsEachPictureHoweverTheBytesCome) {
  const std::vector<std::string> pictures{pictureBytes(1), pictureBytes(2),
                                          pictureBytes(3), pictureBytes(4)};
  for (const bool sized : {true, false}) {
    // Without lengths, a picture ends where the next boundary starts.
    const std::string stream =
        multipart(pictures, sized) + (sized ? "" : "--myboundary\r\n");
    for (const size_t piece :
         {size_t{1}, size_t{3}, size_t{7}, size_t{64}, stream.size()}) {
      std::vector<std::string> found;
      PhAxisMjpegParser parser(
          [&](std::string_view jpeg) { found.emplace_back(jpeg); });
      for (size_t at = 0; at < stream.size(); at += piece)
        parser.feed(stream.data() + at, std::min(piece, stream.size() - at));
      EXPECT_EQ(found, pictures) << "sized " << sized << " piece " << piece;
      EXPECT_EQ(parser.boundary(), "--myboundary");
    }
  }
}

// ── A fake camera ──────────────────────────────────────────────────────────

namespace {

template <typename Predicate> bool waitFor(Predicate done, int ms = 5000) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (!done()) {
    if (std::chrono::steady_clock::now() > until)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return true;
}

// A real JPEG of a w x h picture of one colour.
std::string jpegOf(int w, int h, PhColor colour) {
  PhImage picture(w, h, PhPixelFormat::RGB8);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      picture.setPixel(x, y, colour);
  const auto path = std::filesystem::temp_directory_path() /
                    ("phantom-axis-test-" + std::to_string(w) + ".jpg");
  EXPECT_TRUE(picture.save(path.string().c_str()));
  std::ifstream in(path, std::ios::binary);
  std::string bytes((std::istreambuf_iterator<char>(in)),
                    std::istreambuf_iterator<char>());
  in.close();
  std::filesystem::remove(path);
  return bytes;
}

// Answers as VAPIX does: a Digest challenge to anything without a right
// answer, then the device's properties and a Motion JPEG of three pictures.
struct FakeCamera {
  const std::string user = "root", password = "pass";
  const std::string realm = "AXIS_FAKE", nonce = "0005d3e9a1b2c3d4e5f6";
  std::mutex mutex;
  std::string lastVideoQuery;
  std::atomic<int> refused{0}, streams{0};
  std::string video;
  // The lens, as Optics Control keeps it: what was asked, in order.
  double magnification = 1.0, focus = 0.5;
  std::vector<std::string> lensCalls;
  PhHttpServer server;

  FakeCamera() {
    const std::string jpeg = jpegOf(64, 48, PhColor(1.0f, 0.5f, 0.0f, 1.0f));
    video = multipart({jpeg, jpeg, jpeg}, true);
    server.post("/axis-cgi/opticscontrol.cgi",
                [this](const PhHttpServer::Request &request,
                       PhHttpServer::Reply &reply) {
                  if (authorized(request, "POST", reply))
                    reply.set(200, optics(request.body), "application/json");
                });
    server.get("/axis-cgi/wssession.cgi",
               [this](const PhHttpServer::Request &request,
                      PhHttpServer::Reply &reply) {
                 if (authorized(request, "GET", reply))
                   reply.set(200, "fake-session-token\n");
               });
    server.get("/axis-cgi/usergroup.cgi",
               [this](const PhHttpServer::Request &request,
                      PhHttpServer::Reply &reply) {
                 if (authorized(request, "GET", reply))
                   reply.set(200, "root\nadmin operator viewer\n");
               });
    server.post("/axis-cgi/basicdeviceinfo.cgi",
                [this](const PhHttpServer::Request &request,
                       PhHttpServer::Reply &reply) {
                  if (authorized(request, "POST", reply))
                    reply.set(200,
                              R"({"apiVersion":"1.3","data":{"propertyList":{)"
                              R"("ProdFullName":"AXIS P1465-LE Bullet Camera",)"
                              R"("ProdNbr":"P1465-LE","Version":"11.11.92",)"
                              R"("SerialNumber":"B8A44F000001"}}})",
                              "application/json");
                });
    server.get(
        "/axis-cgi/mjpg/video.cgi", [this](const PhHttpServer::Request &request,
                                           PhHttpServer::Reply &reply) {
          if (!authorized(request, "GET", reply))
            return;
          {
            std::lock_guard lock(mutex);
            lastVideoQuery = "resolution=" + request.param("resolution") +
                             "&fps=" + request.param("fps");
          }
          ++streams;
          reply.set(200, video,
                    "multipart/x-mixed-replace; boundary=myboundary");
        });
    EXPECT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  }
  ~FakeCamera() { server.stop(); }

  int port() const { return server.port(); }

  // Optics Control as a P1475-LE answers it: a 2.9x zoom and a focus, and
  // performAutoFocus (as its documentation's table spells it) refused.
  std::string optics(const std::string &body) {
    const PhArchive request = PhArchive::fromJson(body);
    const std::string method = request.value("method", "");
    const PhArchive &first = request["params"]["optics"][size_t{0}];
    std::lock_guard lock(mutex);
    lensCalls.push_back(method);
    const auto answer = [&](const std::string &data) {
      return R"({"apiVersion":"1.1","method":")" + method + R"(","data":)" +
             data + "}";
    };
    if (method == "getCapabilities")
      return answer(R"({"numberOfOptics":1,"optics":[{"opticsId":"0",)"
                    R"("maxMagnification":2.905,"capabilities":)"
                    R"(["zoom","focus","irCutFilter"]}]})");
    if (method == "getOptics")
      return answer(R"({"numberOfOptics":1,"optics":[{"opticsId":"0",)"
                    R"("focusPosition":)" +
                    std::to_string(focus) +
                    R"(,"focusMoving":false,"magnification":)" +
                    std::to_string(magnification) +
                    R"(,"zoomMoving":false}]})");
    if (method == "setMagnification") {
      magnification = first.value("magnification", 0.0);
      return answer("{}");
    }
    if (method == "setFocus") {
      focus = first.value("position", 0.0);
      return answer("{}");
    }
    if (method == "performAutofocus") {
      focus = 0.38;
      return answer("{}");
    }
    return R"({"apiVersion":"1.1","method":")" + method +
           R"(","error":{"code":2102,"message":"Method not supported"}})";
  }

  // The lens calls after the first `skip`, the reads left out.
  std::vector<std::string> movesSince(size_t skip) {
    std::lock_guard lock(mutex);
    std::vector<std::string> moves;
    for (size_t i = skip; i < lensCalls.size(); ++i)
      if (lensCalls[i] != "getOptics" && lensCalls[i] != "getCapabilities")
        moves.push_back(lensCalls[i]);
    return moves;
  }

  // The client's answer checked as the camera would: the same hash of the
  // same parts.
  bool authorized(const PhHttpServer::Request &request, const char *method,
                  PhHttpServer::Reply &reply) {
    const PhAxisChallenge ours{"Digest",
                               {{"realm", realm},
                                {"nonce", nonce},
                                {"qop", "auth"},
                                {"algorithm", "MD5"}}};
    if (auto given = phAxisParseChallenge(request.header("Authorization"));
        given && given->digest()) {
      auto &p = given->params;
      if (p["username"] == user && p["realm"] == realm && p["nonce"] == nonce &&
          p["uri"].starts_with(request.path)) {
        const auto expected = phAxisParseChallenge(phAxisAuthorization(
            ours, user, password, method, p["uri"],
            static_cast<uint32_t>(std::stoul(p["nc"], nullptr, 16)),
            p["cnonce"]));
        if (expected && expected->params.at("response") == p["response"])
          return true;
      }
    }
    ++refused;
    reply.set(401, "Unauthorized");
    reply.headers.emplace_back("WWW-Authenticate",
                               "Digest realm=\"" + realm + "\", nonce=\"" +
                                   nonce + "\", algorithm=MD5, qop=\"auth\"");
    return false;
  }
};

} // namespace

// The challenge answered, what the camera is read, and its Motion JPEG
// received whole. The wrong password is told as such.
TEST(PhAxisClient, AnswersTheCamerasDigestAndReadsWhatItIs) {
  FakeCamera camera;
  PhAxisClient client("127.0.0.1", camera.port(), "root", "pass");
  const auto info = client.deviceInfo();
  ASSERT_TRUE(info) << client.problem();
  EXPECT_EQ(info->model, "P1465-LE");
  EXPECT_EQ(info->firmware, "11.11.92");
  EXPECT_EQ(info->product, "AXIS P1465-LE Bullet Camera");

  int pictures = 0;
  PhAxisMjpegParser parser([&](std::string_view) { ++pictures; });
  EXPECT_EQ(client.stream("/axis-cgi/mjpg/video.cgi?resolution=64x48",
                          [&](const char *data, size_t size) {
                            parser.feed(data, size);
                            return true;
                          }),
            200);
  EXPECT_EQ(pictures, 3);

  PhAxisClient wrong("127.0.0.1", camera.port(), "root", "nope");
  EXPECT_FALSE(wrong.deviceInfo());
  EXPECT_NE(wrong.problem(), "");
}

// The camera as a device: its pictures on the Color sensor at the size asked
// for, what it is in the panel, and nothing once it is no longer used.
TEST(PhAxisCameraResource, PublishesTheCamerasPictures) {
  FakeCamera fake;
#ifdef _WIN32
  _putenv_s("PHANTOM_AXIS_PASSWORD", "pass");
#else
  setenv("PHANTOM_AXIS_PASSWORD", "pass", 1);
#endif
  PhAxisCameraResource camera;
  camera.setHost("127.0.0.1");
  camera.setPort(fake.port());
  camera.setResolution("64x48");
  camera.setFrameRate(10);
  const auto color = camera.find<PhCameraSensor>("Color");
  ASSERT_TRUE(color);

  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.getFrameCount() >= 3; }))
      << camera.getStatus().message;
  const auto frame = color->latest();
  ASSERT_TRUE(frame);
  ASSERT_TRUE(frame->image);
  EXPECT_EQ(frame->image->width(), 64);
  EXPECT_EQ(frame->image->height(), 48);
  EXPECT_EQ(frame->intrinsics.width, 64);
  EXPECT_GT(frame->intrinsics.fx, 0.0f);
  EXPECT_EQ(camera.getModel(), "P1465-LE");
  EXPECT_EQ(camera.getFirmware(), "11.11.92");
  {
    std::lock_guard lock(fake.mutex);
    EXPECT_EQ(fake.lastVideoQuery, "resolution=64x48&fps=10");
  }

  camera.disable();
  EXPECT_EQ(camera.getStatus().message, "Not in use.");
  const int streams = fake.streams;
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_EQ(fake.streams, streams);
}

// The request each stream comes from: video.cgi for Motion JPEG, media.amp
// for H.264, with the same parameters.
TEST(PhAxisCameraResource, AsksForTheStreamChosen) {
  PhAxisCameraResource camera;
  camera.setResolution("1920x1080");
  camera.setFrameRate(15);
  EXPECT_EQ(camera.videoUri(),
            "/axis-cgi/mjpg/video.cgi?camera=1&resolution=1920x1080&fps=15");
  camera.setStream(PhAxisStream::H264);
  camera.setCompression(30);
  EXPECT_EQ(camera.videoUri(), "/axis-media/media.amp?videocodec=h264&camera=1"
                               "&resolution=1920x1080&fps=15&compression=30");
}

// H.264 over RTSP, behind the camera's authentication, through the engine's
// decoder. Needs an RTSP server: PHANTOM_AXIS_RTSP_PORT names the port of one
// on 127.0.0.1 that serves axis-media/media.amp to root / pass (mediamtx with
// a publisher, for instance); without it, skipped.
TEST(PhAxisCameraResource, ReceivesH264OverRtsp) {
  const char *rtspPort = std::getenv("PHANTOM_AXIS_RTSP_PORT");
  if (!rtspPort || !*rtspPort)
    GTEST_SKIP() << "PHANTOM_AXIS_RTSP_PORT is not set";
  FakeCamera fake; // the VAPIX side: what the camera is
#ifdef _WIN32
  _putenv_s("PHANTOM_AXIS_PASSWORD", "pass");
#else
  setenv("PHANTOM_AXIS_PASSWORD", "pass", 1);
#endif
  PhAxisCameraResource camera;
  camera.setHost("127.0.0.1");
  camera.setPort(fake.port());
  camera.setStream(PhAxisStream::H264);
  camera.setRtspPort(std::atoi(rtspPort));
  camera.setResolution("");
  camera.setFrameRate(0);
  const auto color = camera.find<PhCameraSensor>("Color");
  ASSERT_TRUE(color);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.getFrameCount() >= 10; }, 15000))
      << camera.getStatus().message;
  const auto frame = color->latest();
  ASSERT_TRUE(frame && frame->image);
  EXPECT_GT(frame->image->width(), 0);
  EXPECT_NE(camera.getStatus().message.find("H.264"), std::string::npos)
      << camera.getStatus().message;
  const auto began = std::chrono::steady_clock::now();
  camera.disable();
  EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(4));
}

// A camera that is not there is said to be so, and does not hold up being
// let go.
TEST(PhAxisCameraResource, SaysWhenTheCameraIsNotThere) {
  PhAxisCameraResource camera;
  camera.setHost("127.0.0.1");
  camera.setPort(9); // discard: nothing listens
  camera.enable();
  ASSERT_TRUE(waitFor([&] {
    return camera.getStatus().message.find("does not answer") !=
           std::string::npos;
  })) << camera.getStatus().message;
  const auto began = std::chrono::steady_clock::now();
  camera.disable();
  EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(4));
}

// ── The lens ───────────────────────────────────────────────────────────────

// What the lens can do and where it is, read; moved and focused as asked.
TEST(PhAxisOptics, ReadsAndMovesTheLens) {
  FakeCamera fake;
  PhAxisClient client("127.0.0.1", fake.port(), "root", "pass");
  PhAxisOptics optics;
  std::string error;
  ASSERT_TRUE(PhAxisOpticsControl::readCapabilities(client, optics, error))
      << error;
  EXPECT_TRUE(optics.zoom);
  EXPECT_TRUE(optics.focus);
  EXPECT_FLOAT_EQ(optics.maxMagnification, 2.905f);

  ASSERT_TRUE(PhAxisOpticsControl::setMagnification(client, 1.8f, error))
      << error;
  ASSERT_TRUE(PhAxisOpticsControl::setFocus(client, 0.25f, error)) << error;
  ASSERT_TRUE(PhAxisOpticsControl::read(client, optics, error)) << error;
  EXPECT_NEAR(optics.magnification, 1.8f, 1e-4f);
  EXPECT_NEAR(optics.focusPosition, 0.25f, 1e-4f);
  ASSERT_TRUE(PhAxisOpticsControl::autofocus(client, error)) << error;
  ASSERT_TRUE(PhAxisOpticsControl::read(client, optics, error)) << error;
  EXPECT_NEAR(optics.focusPosition, 0.38f, 1e-4f);
}

// The asset's zoom, on connecting and when set, with the focus searched for
// after; the actuators as a PTZ head's; the lens read back.
TEST(PhAxisCameraResource, PutsTheLensWhereTheAssetSays) {
  FakeCamera fake;
#ifdef _WIN32
  _putenv_s("PHANTOM_AXIS_PASSWORD", "pass");
#else
  setenv("PHANTOM_AXIS_PASSWORD", "pass", 1);
#endif
  PhAxisCameraResource camera;
  camera.setHost("127.0.0.1");
  camera.setPort(fake.port());
  camera.setResolution("64x48");
  camera.setZoom(2.0f); // not in use: nothing moves yet
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_TRUE(fake.movesSince(0).empty());

  camera.enable();
  ASSERT_TRUE(waitFor([&] {
    return std::abs(camera.getCurrentZoom() - 2.0f) < 1e-3f &&
           fake.movesSince(0).size() >= 2;
  })) << camera.getLensProblem();
  EXPECT_EQ(fake.movesSince(0),
            (std::vector<std::string>{"setMagnification", "performAutofocus"}));
  EXPECT_FLOAT_EQ(camera.getMaxZoom(), 2.905f);
  EXPECT_EQ(camera.getLensProblem(), "");

  // The actuators: Zoom 0..1 over the lens's span, Focus as the camera
  // counts it; the Lens sensor reports where it got to.
  size_t before = 0;
  {
    std::lock_guard lock(fake.mutex);
    before = fake.lensCalls.size();
  }
  const auto zoom = camera.findActuator("Zoom");
  const auto focus = camera.findActuator("Focus");
  ASSERT_TRUE(zoom && focus && camera.findActuator("Auto Focus"));
  // The fake's stream ends after three pictures, so it is connected again and
  // again: with the asset's zoom left at 2, each would put the lens back.
  camera.setZoom(0.0f);
  camera.setFocusAfterZoom(false);
  zoom->command(1.0f);
  ASSERT_TRUE(waitFor([&] {
    return std::abs(camera.getCurrentZoom() - 2.905f) < 1e-3f;
  })) << camera.getLensProblem();
  focus->command(0.7f);
  ASSERT_TRUE(waitFor([&] {
    return std::abs(camera.getCurrentFocus() - 0.7f) < 1e-3f;
  })) << camera.getLensProblem();
  EXPECT_EQ(fake.movesSince(before),
            (std::vector<std::string>{"setMagnification", "setFocus"}));
  const auto lens = camera.find<PhLensEncoderSensor>("Lens");
  ASSERT_TRUE(lens);
  ASSERT_TRUE(waitFor([&] {
    const auto rings = lens->latest();
    return rings && std::abs(rings->zoom - 1.0f) < 1e-3f &&
           std::abs(rings->focus - 0.7f) < 1e-3f;
  }));

  // The Autofocus button.
  camera.autofocus();
  ASSERT_TRUE(waitFor([&] {
    return std::abs(camera.getCurrentFocus() - 0.38f) < 1e-3f;
  })) << camera.getLensProblem();
  camera.disable();
}

// ── Events ─────────────────────────────────────────────────────────────────

TEST(PhAxisEvents, ReadsWhatTheCameraSends) {
  const auto event = phAxisParseNotification(
      R"({"apiVersion":"1.0","method":"events:notify","params":{)"
      R"("notification":{"topic":"tns1:Device/tnsaxis:IO/VirtualInput",)"
      R"("timestamp":1796635352617,"message":{"source":{"port":"64"},)"
      R"("key":{},"data":{"active":"0"}}}}})");
  ASSERT_TRUE(event);
  EXPECT_EQ(event->topic, "tns1:Device/tnsaxis:IO/VirtualInput");
  EXPECT_EQ(event->timestamp, 1796635352617);
  EXPECT_EQ(event->source, (PhAxisEventItems{{"port", "64"}}));
  EXPECT_EQ(event->data, (PhAxisEventItems{{"active", "0"}}));
  EXPECT_TRUE(event->key.empty());

  EXPECT_EQ(phAxisConfigureAnswer(
                R"({"apiVersion":"1.0","method":"events:configure","data":{}})"),
            std::string());
  EXPECT_EQ(phAxisConfigureAnswer(
                R"({"apiVersion":"1.0","method":"events:configure","error":)"
                R"({"code":2104,"message":"Could not use supplied event filter"}})"),
            "Could not use supplied event filter (2104)");
  EXPECT_FALSE(phAxisConfigureAnswer(R"({"method":"events:notify"})"));
  EXPECT_FALSE(phAxisParseNotification("not json"));

  // A list of filters made the one expression the camera takes: no spaces
  // round the '|', which it refuses.
  EXPECT_EQ(phAxisTopicExpression(" tns1:VideoSource//. \n\n"
                                  "tns1:Device/tnsaxis:IO//. | a,b\r\n"),
            "tns1:VideoSource//.|tns1:Device/tnsaxis:IO//.|a|b");
  EXPECT_EQ(phAxisTopicExpression(" \n "), "");
}

namespace {

// The camera's event WebSocket: takes one subscription, says it took it, and
// sends what is given -- the state of each port first, as a camera does.
class FakeEventSocket {
public:
  std::vector<std::string> notifications;
  std::string configured;

  bool start() {
    if (!_listener.listen(PhEndpoint(PhIpAddress::loopback(), 0)))
      return false;
    _port = _listener.localEndpoint().port();
    _thread = std::jthread([this] { run(); });
    return true;
  }
  int port() const { return _port; }
  std::string configuredRequest() {
    std::lock_guard lock(_mutex);
    return configured;
  }
  ~FakeEventSocket() {
    _done = true;
    {
      std::lock_guard lock(_mutex);
      if (_server)
        _server->shutdown();
    }
    _listener.shutdown(); // out of an accept nothing came to
  }

private:
  void run() {
    auto connection = _listener.accept();
    if (!connection)
      return;
    PhWebSocket server;
    if (!server.accept(std::move(connection)))
      return;
    {
      std::lock_guard lock(_mutex);
      _server = &server;
    }
    PhWebSocket::Message message;
    if (server.receive(message)) {
      {
        std::lock_guard lock(_mutex);
        configured = message.data;
      }
      server.sendText(R"({"apiVersion":"1.0","context":"phantom",)"
                      R"("method":"events:configure","data":{}})");
      for (const std::string &n : notifications)
        server.sendText(n);
    }
    while (!_done && server.receive(message)) {
    }
    std::lock_guard lock(_mutex);
    _server = nullptr;
  }

  PhTcpListener _listener;
  std::jthread _thread;
  std::mutex _mutex;
  PhWebSocket *_server = nullptr;
  std::atomic<bool> _done{false};
  int _port = 0;
};

std::string notification(const std::string &port, const std::string &state) {
  return R"({"apiVersion":"1.0","method":"events:notify","params":{)"
         R"("notification":{"topic":"tns1:Device/tnsaxis:IO/Port",)"
         R"("timestamp":1,"message":{"source":{"port":")" +
         port + R"("},"key":{},"data":{"state":")" + state + R"("}}}}})";
}

} // namespace

// Subscribed with a session token had over HTTP, to the topics as one
// expression; the events in order, a newer state of a port taking the place of
// its older one still waiting.
TEST(PhAxisEventStream, SubscribesAndPassesOnTheEvents) {
  FakeCamera camera;
  FakeEventSocket socket;
  socket.notifications = {notification("1", "0"), notification("2", "0"),
                          notification("1", "1")};
  ASSERT_TRUE(socket.start());

  PhAxisEventStream stream;
  PhAxisEventStream::Target target;
  target.host = "127.0.0.1";
  target.port = camera.port();
  target.wsPort = socket.port();
  target.user = "root";
  target.password = "pass";
  target.topics = "tns1:Device/tnsaxis:IO/Port\ntns1:VideoSource//.";
  stream.start(target);
  ASSERT_TRUE(waitFor([&] { return stream.connected(); })) << stream.problem();
  EXPECT_NE(socket.configuredRequest().find(
                R"("topicFilter":"tns1:Device/tnsaxis:IO/Port|tns1:VideoSource//.")"),
            std::string::npos)
      << socket.configuredRequest();

  // Each on its own: they all came before the first was taken, so port 1's
  // "1" took the place of its "0".
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  std::vector<std::pair<std::string, std::string>> seen;
  while (auto event = stream.next())
    seen.emplace_back(event->source.at(0).second, event->data.at(0).second);
  EXPECT_EQ(seen, (std::vector<std::pair<std::string, std::string>>{
                      {"1", "1"}, {"2", "0"}}));

  const auto began = std::chrono::steady_clock::now();
  stream.stop();
  EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(2));
  EXPECT_FALSE(stream.connected());
}

// A password refused is said, and not tried again at once.
TEST(PhAxisEventStream, SaysWhenTheCameraRefuses) {
  FakeCamera camera;
  PhAxisEventStream stream;
  PhAxisEventStream::Target target;
  target.host = "127.0.0.1";
  target.port = camera.port();
  target.user = "root";
  target.password = "nope";
  target.topics = "tns1:VideoSource//.";
  stream.start(target);
  ASSERT_TRUE(waitFor([&] { return !stream.problem().empty(); }));
  EXPECT_NE(stream.problem().find("refused"), std::string::npos)
      << stream.problem();
  const int refusedAfterFirst = camera.refused;
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  EXPECT_EQ(camera.refused, refusedAfterFirst);
  stream.stop();
}

// ── A real camera ──────────────────────────────────────────────────────────

// Against a camera on the network: PHANTOM_AXIS_LIVE_HOST names it, and
// PHANTOM_AXIS_LIVE_PASSWORD root's password (not PHANTOM_AXIS_PASSWORD, which
// the fake cameras' tests set). Without them, skipped. Reads the lens and
// searches for the focus (the picture blurs a moment), and hears it done.
TEST(PhAxisLiveCamera, LensAndEvents) {
  const char *host = std::getenv("PHANTOM_AXIS_LIVE_HOST");
  const char *password = std::getenv("PHANTOM_AXIS_LIVE_PASSWORD");
  if (!host || !*host || !password)
    GTEST_SKIP() << "PHANTOM_AXIS_LIVE_HOST is not set";
  PhAxisClient client(host, 80, "root", password);
  PhAxisOptics optics;
  std::string error;
  ASSERT_TRUE(PhAxisOpticsControl::readCapabilities(client, optics, error))
      << error;
  ASSERT_TRUE(PhAxisOpticsControl::read(client, optics, error)) << error;
  std::cout << "lens: x" << optics.magnification << " of x"
            << optics.maxMagnification << ", focus " << optics.focusPosition
            << "\n";

  PhAxisEventStream stream;
  PhAxisEventStream::Target target;
  target.host = host;
  target.user = "root";
  target.password = password;
  target.topics = "tns1:VideoSource//.";
  stream.start(target);
  ASSERT_TRUE(waitFor([&] { return stream.connected(); }, 10000))
      << stream.problem();
  const auto print = [](const PhAxisEvent &event) {
    std::cout << "event: " << event.topic << " "
              << (event.data.empty()
                      ? std::string()
                      : event.data[0].first + "=" + event.data[0].second)
              << "\n";
  };
  // What it sends on subscribing -- the last autofocus's result among it --
  // is not this one's.
  std::this_thread::sleep_for(std::chrono::seconds(1));
  while (auto event = stream.next())
    print(*event);

  ASSERT_TRUE(PhAxisOpticsControl::autofocus(client, error)) << error;
  std::optional<PhAxisEvent> done;
  ASSERT_TRUE(waitFor(
      [&] {
        while (auto event = stream.next()) {
          print(*event);
          if (event->topic == "tns1:VideoSource/tnsaxis:Autofocus")
            done = std::move(event);
        }
        return done.has_value();
      },
      20000));
  ASSERT_FALSE(done->data.empty());
  EXPECT_EQ(done->data[0].first, "focus");
  ASSERT_TRUE(PhAxisOpticsControl::read(client, optics, error)) << error;
  std::cout << "focused at " << optics.focusPosition << "\n";
  stream.stop();
}

// The asset's zoom moves the real lens, and the focus is searched for after;
// the lens is put back where it was.
TEST(PhAxisLiveCamera, AssetZoomMovesTheLens) {
  const char *host = std::getenv("PHANTOM_AXIS_LIVE_HOST");
  const char *password = std::getenv("PHANTOM_AXIS_LIVE_PASSWORD");
  if (!host || !*host || !password)
    GTEST_SKIP() << "PHANTOM_AXIS_LIVE_HOST is not set";
#ifdef _WIN32
  _putenv_s("PHANTOM_AXIS_PASSWORD", password);
#else
  setenv("PHANTOM_AXIS_PASSWORD", password, 1);
#endif
  PhAxisClient client(host, 80, "root", password);
  PhAxisOptics was;
  std::string error;
  ASSERT_TRUE(PhAxisOpticsControl::read(client, was, error)) << error;

  PhAxisCameraResource camera;
  camera.setHost(host);
  camera.setResolution("640x360");
  camera.setFrameRate(5);
  camera.setZoom(1.5f);
  camera.enable();
  ASSERT_TRUE(waitFor(
      [&] {
        return std::abs(camera.getCurrentZoom() - 1.5f) < 0.02f &&
               camera.getCurrentFocus() >= 0.0f;
      },
      30000))
      << camera.getCurrentZoom() << " " << camera.getLensProblem();
  EXPECT_NEAR(camera.getMaxZoom(), 2.905f, 0.01f);
  EXPECT_EQ(camera.getLensProblem(), "");
  std::cout << "at x" << camera.getCurrentZoom() << ", focus "
            << camera.getCurrentFocus() << "\n";

  // Back where it was, by the Zoom actuator this time.
  camera.setZoom(0.0f);
  const float level =
      (was.magnification - 1.0f) / (camera.getMaxZoom() - 1.0f);
  camera.findActuator("Zoom")->command(level);
  EXPECT_TRUE(waitFor(
      [&] {
        return std::abs(camera.getCurrentZoom() - was.magnification) < 0.02f;
      },
      30000))
      << camera.getCurrentZoom() << " " << camera.getLensProblem();
  camera.disable();
}
