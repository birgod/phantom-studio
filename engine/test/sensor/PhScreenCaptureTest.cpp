#ifdef __linux__
#include "PhFakeDesktop.hpp"
#endif
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

#include <core/PhDiagnostic.hpp>
#include <core/PhImage.hpp>
#include <device/screen/PhScreenCapture.hpp>
#include <device/screen/PhScreenPacing.hpp>
#include <device/screen/PhScreenPicture.hpp>
#include <device/sensor/PhSensors.hpp>
#include <media/PhMediaPlayback.hpp>
#include <resource/device/PhScreenCaptureResource.hpp>
#include <video/PhVideoFramePool.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

// The colour of a pixel, as 0xRRGGBBAA.
uint32_t pixel(const PhImage &image, int x, int y) {
  const uint8_t *at = image.data() + (y * image.width() + x) * 4;
  return uint32_t{at[0]} << 24 | uint32_t{at[1]} << 16 | uint32_t{at[2]} << 8 |
         at[3];
}

} // namespace

TEST(PhScreenPicture, IsOpaqueWithRedFirstWhateverTheScreenHas) {
  // Two pixels a row and one of padding; the fourth byte means nothing.
  const uint8_t bytes[] = {1, 2, 3, 0, 4,  5,  6,  9, 0, 0, 0, 0,
                           7, 8, 9, 0, 10, 11, 12, 9, 0, 0, 0, 0};
  PhVideoFramePool pool;
  PhScreenPixels pixels{bytes, 2, 2, 12, true};
  auto image = phScreenPicture(pixels, {}, pool);
  ASSERT_TRUE(image);
  EXPECT_EQ(pixel(*image, 0, 0), 0x030201FFu);
  EXPECT_EQ(pixel(*image, 1, 1), 0x0C0B0AFFu);
  pixels.blueFirst = false;
  image = phScreenPicture(pixels, {}, pool);
  EXPECT_EQ(pixel(*image, 0, 0), 0x010203FFu);
  EXPECT_EQ(pixel(*image, 1, 1), 0x0A0B0CFFu);
}

TEST(PhScreenPicture, ACropLeavesOutItsEdgesAndNeverEverything) {
  std::vector<uint8_t> bytes(8 * 4 * 4);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 8; ++x) {
      bytes[(y * 8 + x) * 4] = static_cast<uint8_t>(x);
      bytes[(y * 8 + x) * 4 + 1] = static_cast<uint8_t>(y);
    }
  PhVideoFramePool pool;
  const PhScreenPixels pixels{bytes.data(), 8, 4, 32, false};
  auto image = phScreenPicture(pixels, {2, 1, 3, 1}, pool);
  ASSERT_TRUE(image);
  EXPECT_EQ(image->width(), 3);
  EXPECT_EQ(image->height(), 2);
  EXPECT_EQ(pixel(*image, 0, 0), 0x020100FFu);
  EXPECT_EQ(pixel(*image, 2, 1), 0x040200FFu);

  image = phScreenPicture(pixels, {100, 0, 100, 2147483647}, pool);
  ASSERT_TRUE(image);
  EXPECT_EQ(image->width(), 1);
  EXPECT_EQ(image->height(), 1);
  EXPECT_EQ(pixel(*image, 0, 0), 0x070000FFu);

  EXPECT_FALSE(phScreenPicture({}, {}, pool));
}

TEST(PhScreenPacing, GivesOutEachPictureAndEachCropOnce) {
  PhScreenPacing pacing;
  using std::chrono::milliseconds;
  EXPECT_FALSE(pacing.take());
  pacing.setCrop({1, 0, 0, 0}); // of nothing there is nothing to give out
  EXPECT_FALSE(pacing.take());
  EXPECT_EQ(pacing.wait(milliseconds(50)), milliseconds(50));
  pacing.holds();
  EXPECT_EQ(pacing.wait(milliseconds(50)), milliseconds(0));
  EXPECT_TRUE(pacing.take());
  EXPECT_FALSE(pacing.take());
  pacing.setCrop({1, 0, 0, 0});
  EXPECT_FALSE(pacing.take());
  pacing.setCrop({2, 0, 0, 0});
  EXPECT_TRUE(pacing.take());
  pacing.holds();
  pacing.holdsNone();
  EXPECT_FALSE(pacing.take());
}

TEST(PhScreenPacing, KeepsTheRateAndWaitsNoLongerThanItIsDue) {
  PhScreenPacing pacing;
  using std::chrono::milliseconds;
  pacing.setMaxRate(20.0);
  pacing.holds();
  EXPECT_TRUE(pacing.take()); // the first at once
  pacing.holds();
  EXPECT_FALSE(pacing.take());
  EXPECT_LE(pacing.wait(milliseconds(1000)), milliseconds(50));
  EXPECT_EQ(pacing.wait(milliseconds(0)), milliseconds(0));
  std::this_thread::sleep_for(milliseconds(51));
  EXPECT_TRUE(pacing.take());
  pacing.holds();
  pacing.setMaxRate(0.0);
  EXPECT_TRUE(pacing.take());
}

TEST(PhScreenCaptureResource, GoesWhereverACameraGoes) {
  EXPECT_TRUE(PhMediaPlayback::isSourceType("ScreenCaptureResource"));
}

// ── On a desktop ────────────────────────────────────────────────────────

#ifdef __linux__
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

bool until(const std::function<bool()> &done,
           std::chrono::milliseconds most = 5000ms) {
  const auto end = Clock::now() + most;
  while (!done()) {
    if (Clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

// An asset that captures the fake desktop, and what came of it.
class PhScreenCaptureResourceTest : public ::testing::Test {
protected:
  void SetUp() override {
    if (!desktop.missing().empty())
      GTEST_SKIP() << desktop.missing();
  }
  void TearDown() override {
    while (capture->isEnabled())
      capture->disable();
  }

  uint64_t count() const {
    return capture->find<PhCameraSensor>("Color")->frameCount();
  }
  std::shared_ptr<const PhImage> last() const {
    const auto frame = capture->find<PhCameraSensor>("Color")->latest();
    return frame ? frame->image : nullptr;
  }
  // Whether the last picture is one of this size, with this in its middle.
  bool shows(int width, int height, uint32_t color) const {
    const auto image = last();
    return image && image->width() == width && image->height() == height &&
           pixel(*image, width / 2, height / 2) == color;
  }
  // In use, chosen, and with the first picture there.
  void run() {
    capture->enable();
    capture->choose();
    ASSERT_TRUE(until([&] { return desktop.sessions() == 1; }));
    ASSERT_TRUE(desktop.show({200, 100, 50}));
    ASSERT_TRUE(until([&] { return shows(64, 48, 0xC86432FF); }))
        << capture->status().message;
  }

  PhFakeDesktop desktop;
  std::shared_ptr<PhScreenCaptureResource> capture =
      std::make_shared<PhScreenCaptureResource>();
};

} // namespace

TEST_F(PhScreenCaptureResourceTest, IsNeverAskedForByItself) {
  capture->enable();
  EXPECT_TRUE(until([&] {
    return capture->status().actions == std::vector<std::string>{"choose"};
  }));
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(desktop.timesAsked(), 0);
  EXPECT_EQ(capture->status().severity, PhSeverity::Info);
}

TEST_F(PhScreenCaptureResourceTest, WhatWasChosenArrivesAsPictures) {
  run();
  EXPECT_EQ(pixel(*last(), 0, 0), 0xFFFFFFFFu);
  EXPECT_EQ(capture->status().severity, PhSeverity::Ok);
  EXPECT_EQ(capture->status().message, "64 x 48");
  ASSERT_TRUE(desktop.show({1, 2, 3}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x010203FF); }));
}

TEST_F(PhScreenCaptureResourceTest, AWindowInALargerBufferIsTheWindowAlone) {
  run();
  ASSERT_TRUE(desktop.show({9, 8, 7, 10, 6, 20, 30}));
  ASSERT_TRUE(until([&] { return shows(20, 30, 0x090807FF); }));
  EXPECT_EQ(pixel(*last(), 0, 0), 0xFFFFFFFFu);
  EXPECT_EQ(pixel(*last(), 19, 29), 0x090807FFu);
}

TEST_F(PhScreenCaptureResourceTest, ACropShowsOnAScreenWhereNothingMoves) {
  run();
  capture->setCropLeft(4);
  capture->setCropBottom(8);
  ASSERT_TRUE(until([&] { return shows(60, 40, 0xC86432FF); }));
  capture->setCropLeft(0);
  capture->setCropBottom(0);
  ASSERT_TRUE(until([&] { return shows(64, 48, 0xC86432FF); }));
  EXPECT_EQ(pixel(*last(), 0, 0), 0xFFFFFFFFu);
}

TEST_F(PhScreenCaptureResourceTest, TheLastOfManyArrivesAtASlowRate) {
  run();
  capture->setMaxRate(4.0f);
  std::this_thread::sleep_for(100ms);
  const uint64_t before = count();
  for (int i = 1; i <= 20; ++i) {
    ASSERT_TRUE(desktop.show({static_cast<uint8_t>(i), 0, 0}));
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x140000FF); }));
  EXPECT_LE(count() - before, 4u);
}

TEST_F(PhScreenCaptureResourceTest, IsAskedForAgainWithoutThePerson) {
  run();
  capture->disable();
  EXPECT_TRUE(until([&] { return desktop.sessions() == 0; }));
  for (int again = 0; again < 2; ++again) {
    capture->enable();
    ASSERT_TRUE(until([&] { return desktop.sessions() == 1; }));
    ASSERT_TRUE(desktop.show({5, 5, 5}));
    ASSERT_TRUE(until([&] { return shows(64, 48, 0x050505FF); }));
    capture->disable();
  }
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, ThePointerIsAskedForOrNot) {
  run();
  EXPECT_EQ(desktop.cursorMode(), 2u);
  capture->setShowsCursor(false);
  EXPECT_TRUE(until([&] { return desktop.cursorMode() == 1; }));
  EXPECT_TRUE(until([&] { return desktop.sessions() == 1; }));
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, ACopyCapturesTheSameBesideIt) {
  run();
  const auto copy = std::make_shared<PhScreenCaptureResource>();
  copy->setChoice(capture->choice());
  copy->enable();
  EXPECT_TRUE(until([&] { return desktop.sessions() == 2; }));
  // What it was given is what the first is asked for with next.
  capture->disable();
  capture->enable();
  EXPECT_TRUE(until([&] { return desktop.sessions() == 2; }));
  EXPECT_EQ(desktop.timesAsked(), 1);
  copy->disable();
}

TEST_F(PhScreenCaptureResourceTest, CanBeChosenBeforeItIsUsed) {
  capture->choose();
  ASSERT_TRUE(until([&] { return !capture->isChoosing(); }));
  // And holds nothing until then.
  EXPECT_TRUE(until([&] { return desktop.sessions() == 0; }));
  capture->enable();
  ASSERT_TRUE(until([&] { return desktop.sessions() == 1; }));
  ASSERT_TRUE(desktop.show({200, 100, 50}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0xC86432FF); }));
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, WhereNothingIsRememberedItLastsAsItIs) {
  desktop.setRemembers(false);
  run();
  capture->disable();
  capture->enable();
  ASSERT_TRUE(desktop.show({5, 6, 7}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x050607FF); }))
      << capture->status().message;
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, ChoosingNothingLeavesWhatThereWas) {
  run();
  desktop.setPerson(PhFakeDesktop::Person::Cancels);
  capture->choose();
  ASSERT_TRUE(until([&] { return !capture->isChoosing(); }));
  EXPECT_EQ(desktop.timesAsked(), 2);
  ASSERT_TRUE(desktop.show({4, 4, 4}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x040404FF); }));
}

TEST_F(PhScreenCaptureResourceTest, EndedOnTheDesktopItStaysEnded) {
  run();
  desktop.endSessions();
  ASSERT_TRUE(until([&] {
    return capture->status().actions == std::vector<std::string>{"choose"};
  }));
  std::this_thread::sleep_for(1200ms); // past where a failure is tried again
  EXPECT_EQ(desktop.sessions(), 0);
  EXPECT_EQ(desktop.timesAsked(), 1);
  // Until it is chosen anew.
  capture->choose();
  ASSERT_TRUE(until([&] { return desktop.sessions() == 1; }));
  ASSERT_TRUE(desktop.show({4, 5, 6}));
  EXPECT_TRUE(until([&] { return shows(64, 48, 0x040506FF); }));
}

TEST_F(PhScreenCaptureResourceTest, WhatIsForgottenIsNotCaptured) {
  run();
  capture->forget();
  EXPECT_TRUE(until([&] { return desktop.sessions() == 0; }));
  EXPECT_TRUE(until([&] {
    return capture->status().actions == std::vector<std::string>{"choose"};
  }));
  EXPECT_EQ(desktop.timesAsked(), 1);
}

TEST_F(PhScreenCaptureResourceTest, GoesAwayAtOnceWhileThePersonThinks) {
  desktop.setPerson(PhFakeDesktop::Person::Thinks);
  capture->choose();
  ASSERT_TRUE(until([&] { return desktop.isAsking(); }));
  EXPECT_TRUE(capture->isChoosing());
  const auto before = Clock::now();
  capture = std::make_shared<PhScreenCaptureResource>();
  EXPECT_LT(Clock::now() - before, 500ms);
  // Its window goes with it.
  EXPECT_TRUE(until([&] { return !desktop.isAsking(); }));
}

#endif

// ── Windows of its own ──────────────────────────────────────────────────

#ifdef _WIN32
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using State = PhScreenCapture::State;

constexpr const wchar_t *kWindowClass = L"PhScreenCaptureTest";

// Sizes are pixels on this thread from here on, however large the screen shows
// things.
void countInPixels() {
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

// A window all of one colour, on a thread of its own.
class ColorWindow {
public:
  ColorWindow(const wchar_t *title, COLORREF color, int width, int height)
      : _thread([=, this] {
          countInPixels();
          WNDCLASSW kind{};
          kind.lpfnWndProc = &ColorWindow::handle;
          kind.lpszClassName = kWindowClass;
          RegisterClassW(&kind); // once does for all of them
          const HWND window = CreateWindowExW(
              WS_EX_NOACTIVATE | WS_EX_TOPMOST, kWindowClass, title, WS_POPUP,
              40, 40, width, height, nullptr, nullptr, nullptr, nullptr);
          SetWindowLongPtrW(window, GWLP_USERDATA, color);
          ShowWindow(window, SW_SHOWNOACTIVATE);
          UpdateWindow(window);
          _window = window;
          MSG message;
          while (GetMessageW(&message, nullptr, 0, 0) > 0)
            DispatchMessageW(&message);
        }) {
    while (!_window)
      std::this_thread::sleep_for(1ms);
  }
  ~ColorWindow() { close(); }

  void close() {
    if (!_thread.joinable())
      return;
    PostMessageW(_window, WM_CLOSE, 0, 0);
    _thread.join();
  }
  void setTitle(const wchar_t *title) { SetWindowTextW(_window, title); }
  void resize(int width, int height) {
    SetWindowPos(_window, nullptr, 0, 0, width, height,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  }

private:
  static LRESULT CALLBACK handle(HWND window, UINT message, WPARAM w,
                                 LPARAM l) {
    if (message == WM_ERASEBKGND) {
      RECT all;
      GetClientRect(window, &all);
      const HBRUSH brush = CreateSolidBrush(
          static_cast<COLORREF>(GetWindowLongPtrW(window, GWLP_USERDATA)));
      FillRect(reinterpret_cast<HDC>(w), &all, brush);
      DeleteObject(brush);
      return 1;
    }
    if (message == WM_DESTROY)
      PostQuitMessage(0);
    return DefWindowProcW(window, message, w, l);
  }

  std::atomic<HWND> _window{nullptr};
  std::thread _thread;
};

// What a machine remembers of a window that was open another time.
std::string remembered(const std::string &title) {
  char path[MAX_PATH];
  const std::string whole(path, GetModuleFileNameA(nullptr, path, MAX_PATH));
  return "window\n" + whole.substr(whole.find_last_of('\\') + 1) +
         "\nPhScreenCaptureTest\n" + title;
}

// A capture of what a token stands for.
struct Captured {
  explicit Captured(const std::string &token) {
    PhScreenCapture::Request request;
    request.token = token;
    const auto grant = PhScreenCapture::ask(request, [] { return true; }, why);
    if (!grant)
      return;
    next = grant->token();
    capture = PhScreenCapture::open(
        grant, false,
        [this](std::shared_ptr<const PhImage> image, int64_t) {
          last = std::move(image);
        },
        why);
  }
  bool until(const std::function<bool()> &done) {
    const auto end = Clock::now() + 5s;
    while (!done()) {
      if (!capture || state != State::Running || Clock::now() > end)
        return false;
      state = capture->pump(20ms);
    }
    return true;
  }
  bool shows(int width, int height, uint32_t color) {
    return until([&] {
      return last && last->width() == width && last->height() == height &&
             pixel(*last, width / 2, height / 2) == color;
    });
  }

  std::string why, next;
  std::unique_ptr<PhScreenCapture> capture;
  std::shared_ptr<const PhImage> last;
  State state = State::Running;
};

class PhScreenCaptureWindowsTest : public ::testing::Test {
protected:
  // A server without a desktop has nothing to capture.
  void SetUp() override {
    countInPixels();
    ColorWindow window(L"Is There One", RGB(1, 2, 3), 64, 48);
    Captured any(remembered("Is There One"));
    if (!any.until([&] { return any.last != nullptr; }))
      GTEST_SKIP() << "This machine captures no windows. " << any.why;
  }
};

} // namespace

TEST_F(PhScreenCaptureWindowsTest, AWindowArrivesInItsSizeAndColours) {
  ColorWindow window(L"A Window", RGB(200, 100, 50), 301, 201);
  Captured captured(remembered("A Window"));
  EXPECT_TRUE(captured.shows(301, 201, 0xC86432FF)) << captured.why;
  window.resize(402, 150);
  EXPECT_TRUE(captured.shows(402, 150, 0xC86432FF));
}

// Nothing else moves in it, so the system has no reason to send another.
TEST_F(PhScreenCaptureWindowsTest, AWindowAtRestIsWholeInEverySize) {
  ColorWindow window(L"A Window", RGB(200, 100, 50), 300, 200);
  Captured captured(remembered("A Window"));
  for (int i = 0; i < 40; ++i) {
    const int width = i % 2 ? 300 + i : 500 - i;
    const int height = i % 3 ? 200 + i : 420 - i;
    window.resize(width, height);
    const bool arrived = captured.shows(width, height, 0xC86432FF);
    ASSERT_TRUE(captured.last) << captured.why;
    ASSERT_TRUE(arrived) << width << " x " << height << " shows as "
                         << captured.last->width() << " x "
                         << captured.last->height();
  }
}

TEST_F(PhScreenCaptureWindowsTest, AWindowIsTheSameUnderAnotherTitle) {
  ColorWindow window(L"One Page", RGB(200, 100, 50), 300, 200);
  const std::string token = Captured(remembered("One Page")).next;
  window.setTitle(L"Another Page");
  // In front of it, of the same program, and even of the title it had.
  ColorWindow other(L"One Page", RGB(5, 6, 7), 300, 200);
  Captured again(token);
  EXPECT_TRUE(again.shows(300, 200, 0xC86432FF)) << again.why;
}

TEST_F(PhScreenCaptureWindowsTest, OnceClosedItGoesByItsTitle) {
  std::string token;
  {
    ColorWindow window(L"One Page", RGB(200, 100, 50), 300, 200);
    token = Captured(remembered("One Page")).next;
  }
  Captured none(token);
  EXPECT_FALSE(none.capture);
  EXPECT_NE(none.why.find("not open: One Page"), std::string::npos) << none.why;

  ColorWindow window(L"One Page", RGB(9, 8, 7), 300, 200);
  ColorWindow other(L"Another Page", RGB(5, 6, 7), 300, 200);
  Captured again(token);
  EXPECT_TRUE(again.shows(300, 200, 0x090807FF)) << again.why;
}

TEST_F(PhScreenCaptureWindowsTest, EndsWithItsWindow) {
  ColorWindow window(L"A Window", RGB(200, 100, 50), 300, 200);
  Captured captured(remembered("A Window"));
  ASSERT_TRUE(captured.shows(300, 200, 0xC86432FF)) << captured.why;
  window.close();
  captured.until([] { return false; });
  EXPECT_EQ(captured.state, State::Ended);
}

#endif
