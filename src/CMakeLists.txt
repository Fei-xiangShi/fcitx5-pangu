# Pure logic, shared by the addon and the unit tests.
add_library(pangu-core STATIC rules.cpp tracker.cpp)
target_link_libraries(pangu-core PRIVATE ICU::uc)
set_target_properties(pangu-core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(pangu-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(pangu MODULE pangu.cpp)
target_link_libraries(
    pangu
    pangu-core
    Fcitx5::Core
    Fcitx5::Config
    Fcitx5::Module::Notifications
)
target_compile_definitions(
    pangu PRIVATE FCITX_GETTEXT_DOMAIN="fcitx5-pangu"
)
fcitx5_add_i18n_definition(TARGETS pangu)
set_target_properties(pangu PROPERTIES PREFIX "")
install(TARGETS pangu DESTINATION "${FCITX_INSTALL_LIBDIR}/fcitx5")

configure_file(pangu.conf.in.in pangu.conf.in @ONLY)
fcitx5_translate_desktop_file(
    "${CMAKE_CURRENT_BINARY_DIR}/pangu.conf.in"
    pangu.conf
)
install(
    FILES "${CMAKE_CURRENT_BINARY_DIR}/pangu.conf"
    DESTINATION "${FCITX_INSTALL_PKGDATADIR}/addon"
    COMPONENT config
)
