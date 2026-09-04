cmake_minimum_required(VERSION 3.10)
project(fcitx5-pangu VERSION 0.1.0 LANGUAGES CXX)

find_package(ECM REQUIRED 1.0.0)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

find_package(Gettext REQUIRED)
find_package(Fcitx5Core REQUIRED)
find_package(Fcitx5Config REQUIRED)
find_package(Fcitx5Module REQUIRED Notifications)
find_package(Fcitx5Utils REQUIRED)

include(ECMUninstallTarget)
include(FeatureSummary)

# Use the compiler settings supported by Fcitx 5 (including C++17).
include("${FCITX_INSTALL_CMAKECONFIG_DIR}/Fcitx5Utils/Fcitx5CompilerSettings.cmake")

add_subdirectory(src)
add_subdirectory(po)

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
