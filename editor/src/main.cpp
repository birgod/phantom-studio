#include "MainWindow.hpp"
#include "PhScene3dView.hpp"
#include <PhCamera3d.hpp>
#include <PhEngine.hpp>
#include <PhMaterial3d.hpp>
#include <PhMeshRenderer3d.hpp>
#include <PhModel3d.hpp>
#include <PhNode3d.hpp>
#include <PhResourceServer.hpp>
#include <PhScene3d.hpp>
#include <QApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <iostream>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  app.setApplicationName("Phantom Studio");

  // Use Vulkan RHI for SDL_GPU interop
  QQuickWindow::setGraphicsApi(QSGRendererInterface::VulkanRhi);
  qmlRegisterType<PhScene3dView>("Phantom", 1, 0, "PhScene3dView");

  // Initialize PhEngine (which initializes PhGraphicsServer with SDL_GPU)
  PhEngine::getInstance().initialize();

  // --- ResourceServer の取得 ---
  auto *rs = PhEngine::getInstance().getServer<PhResourceServer>();
  rs->setProjectRoot(".");

  // --- リソースのロードとシーンの構築 ---
  // 注: ノードより後に宣言することで scene3d が先に破棄される（RAIIの逆順）
  auto material = std::make_shared<PhMaterial3d>();
  auto camera = std::make_shared<PhCamera3d>();
  auto cameraNode = std::make_unique<PhNode3d>("Camera");
  auto modelNode = std::make_unique<PhNode3d>("Duck");
  auto scene3d = std::make_unique<PhScene3d>(); // 最後に宣言 → 最初に破棄

  bool sceneReady = false;

  // create<T> でインスタンスを取得・パス管理。ロードは各リソースのメソッドで行う。
  auto model = rs->create<PhModel3d>("res://Duck.glb");
  if (!model->loadFromFile(rs->resolvePath(model->getPath()))) {
    std::cerr << "Warning: Failed to load model Duck.glb, will not render."
              << std::endl;
  } else if (!model->isGpuReady()) {
    std::cerr << "Warning: Model GPU resources not ready." << std::endl;
  } else if (!material->loadShader("../bin/shader/mesh.vert.spv",
                                   "../bin/shader/mesh.frag.spv")) {
    std::cerr << "Error: Failed to load material shader." << std::endl;
  } else {
    // カメラノード
    cameraNode->transform().setPosition(PhVector3f(0.0f, 0.0f, -5.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    cameraNode->addComponent(camera);

    // モデルノード
    modelNode->transform().setScale(0.01f);
    auto meshRenderer = std::make_shared<PhMeshRenderer3d>();
    meshRenderer->setModel(model);
    meshRenderer->setMaterial(material);
    modelNode->addComponent(meshRenderer);

    // シーン構築
    scene3d->getRootNode()->addChild(cameraNode.get());
    scene3d->getRootNode()->addChild(modelNode.get());
    scene3d->setActiveCamera(camera.get());
    scene3d->start();

    sceneReady = true;
  }

  MainWindow mainWindow;
  if (sceneReady) {
    mainWindow.setScene(scene3d.get());
  }
  mainWindow.show();

  int result = app.exec();

  // Shutdown PhEngine
  PhEngine::getInstance().finalize();

  return result;
}
