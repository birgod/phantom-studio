#include <string_view>

class PhClass {
public:
  virtual std::string_view getClassName() const = 0;
};

#define PH_CLASS(ClassName, BaseClassName)                                     \
public:                                                                        \
  /** Returns the static PhClassInfo structure for this class type. */         \
  static PhClassInfo *StaticClassInfo();                                       \
                                                                               \
  /** Returns the string name of this class. Overrides PhObject. */            \
  std::string_view getClassName() const override { return #ClassName; }        \
                                                                               \
private:                                                                       \
  /* A static helper struct whose constructor performs the registration. */    \
  static struct Registrar {                                                    \
    Registrar();                                                               \
  } _registrar;
