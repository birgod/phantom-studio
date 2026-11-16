#include <core/PhImage.hpp>
#include <device/sensor/PhSensors.hpp>
#include <network/PhHttpServer.hpp>
#include <network/PhIpAddress.hpp>
#include "PhAxisAuth.hpp"
#include "PhAxisCameraResource.hpp"
#include "PhAxisClient.hpp"
#include "PhAxisMjpeg.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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
  PhHttpServer server;

  FakeCamera() {
    const std::string jpeg = jpegOf(64, 48, PhColor(1.0f, 0.5f, 0.0f, 1.0f));
    video = multipart({jpeg, jpeg, jpeg}, true);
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
