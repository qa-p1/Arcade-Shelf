cmake_minimum_required(VERSION 3.25)
project(ArcadeLinkQt LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Network)

add_library(arcade_link_qt STATIC ArcadeLink.h ArcadeLink.cpp
    ArcadeAccelerator.h ArcadeAccelerator.cpp ArcadeShortcuts.h ArcadeShortcuts.cpp
    ArcadeHotkeys.h ArcadeHotkeys.cpp ArcadeSystemSheets.inc
    ArcadeTrayHost.h ArcadeTrayHost.cpp ArcadeInstall.h ArcadeInstall.cpp ArcadeInstallPlatform.cpp
    ArcadePaths.h ArcadePaths.cpp ArcadeAppDirsTable.inc)
target_include_directories(arcade_link_qt PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(arcade_link_qt PUBLIC Qt6::Core Qt6::Network)
if(MSVC)
    target_compile_options(arcade_link_qt PUBLIC /utf-8)
endif()
if(WIN32)
    target_link_libraries(arcade_link_qt PUBLIC advapi32 user32)
endif()

# UI sounds (SPEC §8.8): the shared Glass clips through the OS event-sound path.
# No Qt Multimedia; Linux loads GIO, libcanberra and libpulse-simple at run time.
option(ARCADE_LINK_SOUND "Build ArcadeSound (UI sounds)" ON)
if(ARCADE_LINK_SOUND)
    set_property(TARGET arcade_link_qt PROPERTY AUTORCC ON)
    target_sources(arcade_link_qt PRIVATE ArcadeSound.h ArcadeSound.cpp ArcadeSoundOs.cpp arcade_sounds.qrc)
    target_compile_definitions(arcade_link_qt PUBLIC ARCADE_LINK_SOUND=1)
    if(WIN32)
        target_link_libraries(arcade_link_qt PUBLIC winmm shell32)
    elseif(APPLE)
        target_link_libraries(arcade_link_qt PUBLIC "-framework CoreFoundation" "-framework AudioToolbox")
    endif()
endif()

option(ARCADE_LINK_BUILD_TESTS "Build conformance and interop tests" ON)
if(ARCADE_LINK_BUILD_TESTS)
find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
enable_testing()
add_executable(startup-probe examples/startup-probe.cpp)
target_link_libraries(startup-probe PRIVATE arcade_link_qt)
# The helper tst_Unpacked copies into a fake AppDir and runs from there (no Qt).
add_executable(unpacked-probe tests/unpacked_probe.cpp)
target_include_directories(unpacked-probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set(ARCADE_LINK_TESTS Vectors Server Install TrayHost Methods Paths Trim Unpacked Hotkeys)
if(ARCADE_LINK_SOUND)
    list(APPEND ARCADE_LINK_TESTS Sound)
endif()
foreach(test_name IN LISTS ARCADE_LINK_TESTS)
    add_executable(tst_${test_name} tests/tst_${test_name}.cpp)
    target_link_libraries(tst_${test_name} PRIVATE arcade_link_qt Qt6::Test)
    target_compile_definitions(tst_${test_name} PRIVATE
        ARCADE_LINK_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/../spec/vectors"
        ARCADE_LINK_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures"
        ARCADE_LINK_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../crates/arcade-link/data"
        ARCADE_LINK_INSTALL_STRINGS="${CMAKE_CURRENT_SOURCE_DIR}/../assets/strings/install.json")
    if(test_name STREQUAL "Unpacked")
        target_include_directories(tst_Unpacked PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_definitions(tst_Unpacked PRIVATE ARCADE_UNPACKED_PROBE="$<TARGET_FILE:unpacked-probe>")
        add_dependencies(tst_Unpacked unpacked-probe)
    endif()
    # Windows QtTest may otherwise select debugger output instead of stdout.
    add_test(NAME ${test_name} COMMAND tst_${test_name} -o -,txt
        -o "${CMAKE_CURRENT_BINARY_DIR}/${test_name}.txt,txt" -v2)
endforeach()
# The QML design kit (design/qml/Arcade), when Qt Quick Test is installed
# (required with -DARCADE_LINK_REQUIRE_DESIGN_TESTS=ON, as in CI).
option(ARCADE_LINK_REQUIRE_DESIGN_TESTS "Fail when Qt Quick Test is missing" OFF)
# Not on macOS: Qt 6.8's OpenGL wrapper links the AGL framework, which current
# macOS SDKs no longer ship, so Qt Quick Test executables fail to link there.
if(ARCADE_LINK_REQUIRE_DESIGN_TESTS)
    find_package(Qt6 6.8 REQUIRED COMPONENTS QuickTest Quick)
elseif(NOT APPLE)
    find_package(Qt6 6.8 QUIET COMPONENTS QuickTest Quick)
endif()
if(Qt6QuickTest_FOUND)
    add_executable(tst_Design tests/tst_Design.cpp)
    target_link_libraries(tst_Design PRIVATE Qt6::QuickTest Qt6::Quick)
    target_compile_definitions(tst_Design PRIVATE
        QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/qml"
        ARCADE_DESIGN_QML="${CMAKE_CURRENT_SOURCE_DIR}/../design/qml")
    add_test(NAME Design COMMAND tst_Design -import "${CMAKE_CURRENT_SOURCE_DIR}/../design/qml" -platform offscreen
        -o -,txt -o "${CMAKE_CURRENT_BINARY_DIR}/Design.txt,txt")
endif()
endif()
