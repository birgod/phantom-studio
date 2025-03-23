#pragma once

#include <QRhiWidget>

class QRhi;
class QRhiTexture;
class QRhiBuffer;
class QRhiSampler;
class QRhiShaderResourceBindings;
class QRhiGraphicsPipeline;

class Widget : public QRhiWidget {
  Q_OBJECT

public:
  explicit Widget(QWidget *parent = nullptr);
  ~Widget() override;

protected:
  void initialize(QRhiCommandBuffer *cb) override;
  void render(QRhiCommandBuffer *cb) override;
  void releaseResources() override;

private:
  std::unique_ptr<QRhiTexture> m_redTexture;
  std::unique_ptr<QRhiBuffer> m_vertexBuffer;
  std::unique_ptr<QRhiSampler> m_sampler;
  std::unique_ptr<QRhiShaderResourceBindings> m_shaderBindings;
  std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
  QRhi *m_lastRhi = nullptr;
};
