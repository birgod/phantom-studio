# PhantomStudio already runs Conan through cmake/PhConanInstall.cmake.
# This hook is loaded by Qt Creator before the top-level CMakeLists.txt, so the
# setting must live here rather than in the project file.
set(QT_CREATOR_SKIP_CONAN_SETUP ON CACHE BOOL
    "Use PhantomStudio's Conan integration instead of Qt Creator's auto-setup"
    FORCE
)
