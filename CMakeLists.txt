cmake_minimum_required(VERSION 3.24)
project(VrAssistent VERSION 0.12.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
    # Laufzeit fest einbinden: keine Visual-C++-Installation nötig, keine Zusatz-DLLs in iRacing.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8 /W4 /EHsc "$<$<COMPILE_LANGUAGE:CXX>:/permissive->")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        add_compile_options(-Wno-missing-field-initializers)
    endif()
else()
    add_compile_options(-Wall -Wextra)
endif()

# Feste Ausgabeordner, auch bei Visual Studio ohne Unterordner je Konfiguration.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>")
set(VRA_TEST_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/tests>")

# --- Plattformunabhängiger Kern ---------------------------------------------------------------
add_library(core STATIC
    src/core/calibration.cpp
    src/core/wheel_finder.cpp src/core/road_shake.cpp src/core/resolution.cpp
    src/core/config.cpp
    src/core/driver_hand.cpp
    src/core/grip.cpp
    src/core/hand.cpp
    src/core/hand_mesh.cpp
    src/core/hand_steady.cpp
    src/core/holo_window.cpp
    src/core/light.cpp
    src/core/pad.cpp
    src/core/shadow.cpp
    src/core/telemetry.cpp
    src/core/wheel.cpp
    src/core/zero_key.cpp)
target_include_directories(core PUBLIC src)

enable_testing()
add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE core)
set_target_properties(core_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${VRA_TEST_DIRECTORY})
add_test(NAME core COMMAND core_tests)

if(NOT WIN32)
    message(STATUS "Kein Windows: Es werden nur Kern und Kern-Tests gebaut.")
    return()
endif()

# --- Abhängigkeiten ---------------------------------------------------------------------------
include(FetchContent)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
FetchContent_Declare(openxr URL https://github.com/KhronosGroup/OpenXR-SDK/archive/refs/tags/release-1.1.67.tar.gz)
FetchContent_Declare(imgui URL https://github.com/ocornut/imgui/archive/refs/tags/v1.92.9b.tar.gz)
FetchContent_MakeAvailable(openxr imgui)
set_target_properties(openxr_loader PROPERTIES MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")

function(add_version_info target type description)
    set(RC_FILETYPE ${type})
    set(RC_DESCRIPTION ${description})
    get_target_property(name ${target} OUTPUT_NAME)
    if(type EQUAL 1)
        set(RC_FILENAME "${name}.exe")
    else()
        set(RC_FILENAME "${name}.dll")
    endif()
    configure_file(res/version.rc.in ${CMAKE_CURRENT_BINARY_DIR}/${target}_version.rc @ONLY)
    target_sources(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/${target}_version.rc)
endfunction()

# Materialtexturen der Handschuhe stecken in jeder Datei, die Hände zeichnet.
set(GLOVE_TEXTURES ${CMAKE_CURRENT_SOURCE_DIR}/res/glove_textures.bin)
configure_file(res/glove.rc.in ${CMAKE_CURRENT_BINARY_DIR}/glove.rc @ONLY)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/glove.rc PROPERTIES OBJECT_DEPENDS ${GLOVE_TEXTURES})

# --- Gemeinsame Windows-Bausteine -------------------------------------------------------------
add_library(vrwin STATIC
    src/win/common.cpp
    src/win/hand_overlay.cpp
    src/win/game_depth.cpp
    src/win/gpu_timer.cpp
    src/win/hand_renderer.cpp
    src/win/hand_shadow.cpp
    src/win/hint_image.cpp
    src/win/leap_source.cpp
    src/win/lettering.cpp
    src/win/pad_image.cpp
    src/win/pad_input.cpp
    src/win/pad_overlay.cpp
    src/win/scene_binding.cpp
    src/win/telemetry_source.cpp
    src/win/xr_api.cpp)
target_link_libraries(vrwin PUBLIC core OpenXR::headers d3d11 shell32 ole32 user32 gdi32)
target_compile_definitions(vrwin PUBLIC UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS VRA_VERSION="${PROJECT_VERSION}")

# --- OpenXR-Layer (wird von iRacing geladen) ---------------------------------------------------
add_library(layer SHARED src/layer/drive_report.cpp src/layer/layer.cpp ${CMAKE_CURRENT_BINARY_DIR}/glove.rc)
target_link_libraries(layer PRIVATE vrwin)
set_target_properties(layer PROPERTIES OUTPUT_NAME VrAssistentLayer PREFIX "")
add_version_info(layer 2 "VR-Assistent OpenXR-Layer (Haende in iRacing)")

# --- Programm ---------------------------------------------------------------------------------
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR})
target_link_libraries(imgui PUBLIC d3d11 d3dcompiler dwmapi gdi32 user32)

add_executable(app WIN32
    src/app/capture.cpp
    src/app/main.cpp
    src/app/menu_session.cpp
    src/app/pad_keys.cpp
    src/app/scene_renderer.cpp
    src/app/setup.cpp
    src/app/system.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/glove.rc
    res/app.rc)
target_link_libraries(app PRIVATE vrwin imgui OpenXR::openxr_loader dxgi dwmapi windowsapp advapi32)
set_target_properties(app PROPERTIES OUTPUT_NAME VR-Assistent)
if(MSVC)
    target_link_options(app PRIVATE /MANIFEST:NO)  # eigenes Manifest steht in app.rc
endif()
add_version_info(app 1 "VR-Assistent")
add_custom_command(TARGET app POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/res/VrAssistentLayer.json $<TARGET_FILE_DIR:app>)

# --- Hand-Stabilisator: eigenständig, hilft jedem Programm, das Hände von Ultraleap liest -----------
add_executable(stabil WIN32 src/stabil/main.cpp src/stabil/sensor_hints.cpp src/stabil/stabil.rc)
target_link_libraries(stabil PRIVATE vrwin comctl32)
set_target_properties(stabil PROPERTIES OUTPUT_NAME Hand-Stabilisator)
if(MSVC)
    target_link_options(stabil PRIVATE /MANIFEST:NO)
endif()
add_version_info(stabil 1 "Hand-Stabilisator")
install(TARGETS stabil RUNTIME DESTINATION . COMPONENT stabilisator)
install(FILES src/stabil/hand_stream.h src/stabil/README.md DESTINATION . COMPONENT stabilisator)

# --- Paket: cmake --install <build> --component paket --prefix <Ziel> ---------------------------
install(TARGETS app layer RUNTIME DESTINATION . COMPONENT paket)
install(FILES res/VrAssistentLayer.json README.md DESTINATION . COMPONENT paket)
install(FILES ${imgui_SOURCE_DIR}/LICENSE.txt DESTINATION Lizenzen RENAME DearImGui.txt COMPONENT paket)
install(FILES ${openxr_SOURCE_DIR}/LICENSE DESTINATION Lizenzen RENAME OpenXR-SDK.txt COMPONENT paket)

# --- Testumgebung ohne Brille, Sensor und iRacing ----------------------------------------------
option(VRA_BUILD_TESTS "Nachgebaute Laufzeit, Sensor und iRacing-Attrappe bauen" ON)
if(VRA_BUILD_TESTS)
    add_library(mock_runtime SHARED tests/mock_runtime.cpp)
    target_link_libraries(mock_runtime PRIVATE vrwin dxgi)
    add_library(fake_leapc SHARED tests/fake_leapc.cpp)
    target_link_libraries(fake_leapc PRIVATE core)
    set_target_properties(fake_leapc PROPERTIES OUTPUT_NAME LeapC)
    add_executable(fake_sim tests/fake_sim.cpp)
    target_link_libraries(fake_sim PRIVATE vrwin OpenXR::openxr_loader advapi32)
    set_target_properties(fake_sim PROPERTIES OUTPUT_NAME iRacingSim64DX11)
    add_executable(stream_check tests/stream_check.cpp)
    target_compile_definitions(stream_check PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_definitions(fake_leapc PRIVATE _CRT_SECURE_NO_WARNINGS)
    add_executable(fake_ui WIN32 tests/fake_ui.cpp)
    target_link_libraries(fake_ui PRIVATE user32 gdi32)
    target_compile_definitions(fake_ui PRIVATE UNICODE _UNICODE)
    set_target_properties(fake_ui PROPERTIES OUTPUT_NAME iRacingUI)
    add_executable(hand_preview tests/hand_preview.cpp ${CMAKE_CURRENT_BINARY_DIR}/glove.rc)
    target_link_libraries(hand_preview PRIVATE vrwin)
    set_target_properties(mock_runtime fake_leapc fake_sim stream_check fake_ui hand_preview PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${VRA_TEST_DIRECTORY})
    add_custom_command(TARGET mock_runtime POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/mock_runtime.json $<TARGET_FILE_DIR:mock_runtime>)
endif()
