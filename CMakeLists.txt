cmake_minimum_required(VERSION 3.10)
project(fcitx5-pangu VERSION 0.2.0 LANGUAGES CXX)

find_package(ECM REQUIRED 1.0.0)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

option(ENABLE_TEST "Build and run the test suite" ON)

find_package(Gettext REQUIRED)
find_package(ICU REQUIRED COMPONENTS uc)
find_package(Fcitx5Core 5.1.2 REQUIRED)
find_package(Fcitx5Config REQUIRED)
find_package(Fcitx5Module REQUIRED Notifications)
find_package(Fcitx5Utils REQUIRED)
if (ENABLE_TEST)
    find_package(Fcitx5ModuleTestIM REQUIRED)
endif()

include(ECMUninstallTarget)
include(FeatureSummary)

# Use the compiler settings supported by Fcitx 5.
include("${FCITX_INSTALL_CMAKECONFIG_DIR}/Fcitx5Utils/Fcitx5CompilerSettings.cmake")

add_subdirectory(src)
add_subdirectory(po)

if (ENABLE_TEST)
    enable_testing()
    add_subdirectory(test)
endif()

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
