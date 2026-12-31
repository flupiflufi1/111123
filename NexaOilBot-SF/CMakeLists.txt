cmake_minimum_required(VERSION 3.20)
project(NexaOilBot VERSION 1.5 LANGUAGES CXX)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_DEBUG FALSE)

set(SF_SDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../SAMPFUNCS-SDK-5.7.1 (1)/cmake-sf-plugin")
list(APPEND CMAKE_MODULE_PATH "${SF_SDK_ROOT}/cmake")
set(SFAPI_LIBRARY "${SF_SDK_ROOT}/lib/SFAPI/SAMPFUNCS.lib")
set(SFAPI_INCLUDE_DIR "${SF_SDK_ROOT}/lib/SFAPI")
find_package(SFAPI REQUIRED)

add_library(NexaOilBot SHARED
    src/dllmain.cpp
    src/plugin.cpp
    src/flight.cpp
    src/cycle.cpp
    src/game_events.cpp
    src/menu.cpp
    src/menu_pages.cpp
    src/cursor.cpp
    src/mouse_input.cpp
    src/routes.cpp
    src/route_crypto.cpp
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/backends/imgui_impl_dx9.cpp
    third_party/imgui/backends/imgui_impl_win32.cpp
    src/cursor.h
    src/game_events.h
    src/flight.h
    src/cycle.h
    src/menu.h
    src/menu_pages.h
    src/mouse_input.h
    src/plugin.h
    src/routes.h
    src/route_crypto.h
    third_party/imgui/LICENSE.txt
)
target_compile_features(NexaOilBot PRIVATE cxx_std_17)
target_include_directories(NexaOilBot PRIVATE third_party/imgui third_party/imgui/backends)
target_link_libraries(NexaOilBot PRIVATE SFAPI bcrypt comctl32 d3d9 user32 windowscodecs)
target_compile_definitions(NexaOilBot PRIVATE
    SAMPFUNCS_SAMPVER_037R3_1
    NEXAOILBOT_VERSION="${PROJECT_VERSION}"
)
set_target_properties(NexaOilBot PROPERTIES
    SUFFIX ".sf"
    WIN32_EXECUTABLE TRUE
    INTERPROCEDURAL_OPTIMIZATION FALSE
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out"
)

if(MSVC)
    target_link_options(NexaOilBot PRIVATE "/MANIFEST:NO" "/NXCOMPAT:NO")
    target_compile_options(NexaOilBot PRIVATE
        "/Zc:threadSafeInit-"
        "/utf-8"
        "$<$<NOT:$<CONFIG:Debug>>:/Gy>"
    )
endif()

add_executable(NexaOilRoutePacker
    src/route_pack.cpp
    src/route_crypto.cpp
    src/routes.cpp
    src/route_crypto.h
    src/routes.h
)
target_compile_features(NexaOilRoutePacker PRIVATE cxx_std_17)
target_link_libraries(NexaOilRoutePacker PRIVATE bcrypt)

set(ROUTE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../NexaOilBot/resource/NexaOilBot/route")
set(ROUTE_SOURCE_FILES
    "${ROUTE_SOURCE_DIR}/242.route"
    "${ROUTE_SOURCE_DIR}/243.route"
    "${ROUTE_SOURCE_DIR}/244.route"
    "${ROUTE_SOURCE_DIR}/245.route"
    "${ROUTE_SOURCE_DIR}/247.route"
    "${ROUTE_SOURCE_DIR}/248.route"
)
add_custom_target(PackRoutes
    COMMAND "$<TARGET_FILE:NexaOilRoutePacker>" "${ROUTE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/out/$<CONFIG>/NexaOilBot/routes"
    DEPENDS NexaOilRoutePacker ${ROUTE_SOURCE_FILES}
    VERBATIM
)
add_dependencies(NexaOilBot PackRoutes)

set(NEXAOIL_RESOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../NexaOilBot/resource/NexaOilBot")
add_custom_command(TARGET NexaOilBot POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${NEXAOIL_RESOURCE_DIR}/img" "$<TARGET_FILE_DIR:NexaOilBot>/NexaOilBot/img"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${NEXAOIL_RESOURCE_DIR}/chest" "$<TARGET_FILE_DIR:NexaOilBot>/NexaOilBot/chest"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${NEXAOIL_RESOURCE_DIR}/config" "$<TARGET_FILE_DIR:NexaOilBot>/NexaOilBot/config"
    VERBATIM
)
