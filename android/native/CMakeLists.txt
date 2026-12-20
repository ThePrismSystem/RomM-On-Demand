# libromm-kit.so: the RomM kit's native side as a library of its own, for an app that has no native
# build to add it to. The app sets ROMM_LIBS to the folder with <ABI>/libromm.so and loads
# "romm-kit" before it starts RomMManager.
cmake_minimum_required(VERSION 3.22)
project(romm_kit CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(romm-kit SHARED)
include(RomMKit.cmake)
romm_kit_add(romm-kit "${ROMM_LIBS}/${ANDROID_ABI}/libromm.so")
target_link_libraries(romm-kit PRIVATE log)
