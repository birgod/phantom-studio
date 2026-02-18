#pragma once

#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhScene3d;

class PhScene3dView : public QQuickItem {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhScene3dView)

public:
  explicit PhScene3dView(QQuickItem *parent = nullptr);
  virtual ~PhScene3dView() override;

  void setScene(PhScene3d *scene);

signals:

protected:
  bool isTextureProvider() const override { return true; }
  QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;

private slots:
  void handleWindowChanged(QQuickWindow *window);
  void handleBeforeRendering();
  void handleBeforeSynchronizing();
  void invalidateSceneGraph();

private:
  void releaseResources() override;

  class PhScene3dViewNode;
  PhScene3dViewNode *m_node = nullptr;
  PhScene3d *m_scene = nullptr; // non-owning
};
