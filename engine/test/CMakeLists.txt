find_package(GTest REQUIRED CONFIG)

enable_testing()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/core)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/math)
