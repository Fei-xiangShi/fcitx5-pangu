configure_file(testdir.h.in "${CMAKE_CURRENT_BINARY_DIR}/testdir.h" @ONLY)

add_executable(testrules testrules.cpp)
target_link_libraries(testrules pangu-core)
add_test(NAME testrules COMMAND testrules)

add_executable(testtracker testtracker.cpp)
target_link_libraries(testtracker pangu-core)
add_test(NAME testtracker COMMAND testtracker)

# The integration test loads the real addon from the build tree.
add_custom_target(copy-pangu-addon
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/addon"
    COMMAND "${CMAKE_COMMAND}" -E copy "${PROJECT_BINARY_DIR}/src/pangu.conf"
            "${CMAKE_CURRENT_BINARY_DIR}/addon/pangu.conf"
    DEPENDS pangu.conf.in-fmt)

add_executable(testpangu testpangu.cpp)
target_include_directories(testpangu PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(testpangu Fcitx5::Core Fcitx5::Config Fcitx5::Module::TestIM)
add_dependencies(testpangu pangu copy-pangu-addon)
add_test(NAME testpangu COMMAND testpangu)
