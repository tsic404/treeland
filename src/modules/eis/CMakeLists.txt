find_package(TreelandProtocols REQUIRED)
pkg_check_modules(LIBEIS REQUIRED IMPORTED_TARGET libeis-1.0)

waylib_generate_qtwayland_server_protocol(libtreeland
    PROTOCOL ${TREELAND_PROTOCOLS_DATA_DIR}/treeland-eis-unstable-v1.xml
    BASENAME treeland-eis-unstable-v1
)

set(STAGE_EIS_SRCS
    ${CMAKE_CURRENT_SOURCE_DIR}/eiscontext.h
    ${CMAKE_CURRENT_SOURCE_DIR}/eiscontext.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/eisinputdevice.h
    ${CMAKE_CURRENT_SOURCE_DIR}/eisinputdevice.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/eismanager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/eismanager.cpp
)

impl_treeland(
    NAME
        module_eis
    SOURCE
        ${STAGE_EIS_SRCS}
    INCLUDE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    LINK
        PkgConfig::LIBEIS
)
