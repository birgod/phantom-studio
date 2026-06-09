#include "PhApplication.hpp"
#include <QtGlobal>

int main(int argc, char *argv[]) {
  if (!qEnvironmentVariableIsSet("QT_QUICK_CONTROLS_STYLE")) {
    qputenv("QT_QUICK_CONTROLS_STYLE", "FluentWinUI3");
  }

  PhApplication app(argc, argv);
  return app.run();
}
