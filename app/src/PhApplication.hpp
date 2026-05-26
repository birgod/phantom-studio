#pragma once

#include <QApplication>

class PhApplication : public QApplication {
  Q_OBJECT
public:
  PhApplication(int &argc, char **argv);
  ~PhApplication();
  int run();
};
