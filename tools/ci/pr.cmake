# Initial cache for the pull request build (cmake -C): the engine, the editor,
# the runtime, the tests, and the plugins whose dependencies are no heavier than
# a small Conan package.
set(CMAKE_BUILD_TYPE Release CACHE STRING "")
foreach(ID AXIS BOX2D BULLET CLAUDE DIME FEETECH FREED GEMINI HAP JOLT OPENAI
           PANASONICPTZ SQLITE URG VISCA VMC VRM ZEROMQ)
    set(PH_ENABLE_${ID} ON CACHE BOOL "")
endforeach()
