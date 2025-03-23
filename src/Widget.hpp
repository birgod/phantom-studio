#pragma once

#include <QRhiWidget>
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>

class QRhiBuffer;
class QRhiSampler;
class QRhiGraphicsPipeline;
class QRhiShaderResourceBindings;
class QRhiTexture;
class QOpenGLContext;

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

class Engine {
private:
  std::thread thread_;
  std::atomic<void *> _windowHandle = nullptr;
  std::atomic<void *> _deviceContext = nullptr;
  std::atomic<uintptr_t> _textureHandle = 0;
  std::atomic<bool> running_ = false;
  std::atomic<bool> paused_ = false;
  std::mutex mutex_;

  void mainLoop() {

    // Force single thread
    // bgfx::renderFrame();

    // bgfxの初期化
    bgfx::Init init;
    init.type = bgfx::RendererType::OpenGL;

    init.debug = true;
    init.profile = true;

    init.resolution.width = 640;
    init.resolution.height = 480;
    init.resolution.reset = BGFX_RESET_NONE;

    // 完全なヘッドレスモード設定
    // init.platformData.nwh = _windowHandle;
    // init.platformData.ndt = nullptr;
    init.platformData.nwh = nullptr;
    init.platformData.ndt = _windowHandle;
    // init.platformData.backBuffer = nullptr;
    // init.platformData.backBufferDS = nullptr;
    init.platformData.context = _deviceContext;
    init.platformData.type = bgfx::NativeWindowHandleType::Wayland;

    // 重要な設定：キャパビリティフラグを設定
    init.capabilities = BGFX_CAPS_TEXTURE_BLIT | BGFX_CAPS_TEXTURE_READ_BACK;
    // init.capabilities = BGFX_CAPS_TEXTURE_BLIT;

    if (!bgfx::init(init)) {
      qWarning() << "Failed to initialize bgfx";
      return;
    }

    // テクスチャサイズ
    int m_textureWidth = 640;
    int m_textureHeight = 480;

    // テクスチャの作成 - ヘッドレスモードで使用可能なフラグを指定
    bgfx::TextureHandle m_bgfxTextureHandle =
        bgfx::createTexture2D(m_textureWidth, m_textureHeight, false, 1,
                              bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);

    if (!bgfx::isValid(m_bgfxTextureHandle)) {
      qWarning() << "Failed to create bgfx texture";
      bgfx::shutdown();
      return;
    }

    bgfx::frame();

    qDebug() << bgfx::overrideInternal(m_bgfxTextureHandle, _textureHandle);

    // フレームバッファの作成
    // 第三引数のtrueはテクスチャを所有することを示す
    bgfx::FrameBufferHandle m_bgfxFrameBuffer =
        bgfx::createFrameBuffer(1, &m_bgfxTextureHandle, true);

    if (!bgfx::isValid(m_bgfxFrameBuffer)) {
      qWarning() << "Failed to create bgfx frame buffer";
      bgfx::destroy(m_bgfxTextureHandle);
      bgfx::shutdown();
      return;
    }

    // この設定も重要: ビューを正しく設定
    // 全てのビューIDに対してフレームバッファを設定
    bgfx::setViewFrameBuffer(0, m_bgfxFrameBuffer);
    bgfx::setViewRect(0, 0, 0, m_textureWidth, m_textureHeight);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0xFF0000FF, 1.0f,
                       0);

    // Rendering loop
    while (running_) {
      if (!paused_) {
        std::lock_guard<std::mutex> lock(mutex_);

        // 毎フレーム、ビューを明示的に設定
        bgfx::reset(m_textureWidth, m_textureHeight, BGFX_RESET_NONE);
        bgfx::setViewRect(0, 0, 0, m_textureWidth, m_textureHeight);
        bgfx::setViewFrameBuffer(0, m_bgfxFrameBuffer);
        bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0xFF0000FF,
                           1.0f, 0);

        // モードを明示的に設定
        bgfx::setViewMode(0, bgfx::ViewMode::Default);

        // レンダリングパスにタッチ
        bgfx::touch(0);

        // ここに追加のレンダリング...

        // フレームを進める
        // 注意: frame()呼び出しは必ず最後に行う
        bgfx::frame();

        // std::cout << "render!" << std::endl;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(16)); // ~60fps
    }

    // クリーンアップ
    if (bgfx::isValid(m_bgfxFrameBuffer)) {
      bgfx::destroy(m_bgfxFrameBuffer);
    }

    if (bgfx::isValid(m_bgfxTextureHandle)) {
      bgfx::destroy(m_bgfxTextureHandle);
    }

    // bgfxをシャットダウン
    bgfx::shutdown();
  }

public:
  Engine() {}
  ~Engine() { stop(); }

  void start(void *windowHandle, quintptr textureHandle,
             void *deviceContext = nullptr) {
    if (!running_) {
      _windowHandle = windowHandle;
      _textureHandle = textureHandle;
      _deviceContext = deviceContext;
      running_ = true;
      paused_ = false;
      thread_ = std::thread(&Engine::mainLoop, this);
    }
  }

  void stop() {
    running_ = false;
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  void pause() { paused_ = true; }

  void resume() { paused_ = false; }

  bool isRunning() const { return running_ && !paused_; }

  bool isPaused() const { return paused_; }
};

class Widget : public QRhiWidget {
  Q_OBJECT

public:
  explicit Widget(QWidget *parent = nullptr);
  ~Widget() override;

protected:
  void initialize(QRhiCommandBuffer *cb) override;
  void render(QRhiCommandBuffer *cb) override;

private:
  void cleanupResources();
  void setupTextureSharing();

  // QRhiリソース
  QRhi *m_lastRhi = nullptr;
  std::unique_ptr<QRhiBuffer> m_vertexBuffer;
  std::unique_ptr<QRhiSampler> m_sampler;
  std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
  std::unique_ptr<QRhiShaderResourceBindings> m_shaderBindings;
  std::unique_ptr<QRhiTexture> m_rhiTexture;

  // テクスチャサイズ
  int m_textureWidth;
  int m_textureHeight;

  QOpenGLContext *_bgfxContext = nullptr;
  Engine _engine;
};
