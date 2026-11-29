cmake_minimum_required(VERSION 3.16)
project(wada_pane VERSION 0.3.0 LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# CUI's Cocoa backend is Objective-C; the language must be enabled at the top
# level so wada-c's runtime target can use it from its subdirectory.
if(APPLE)
    enable_language(OBJC)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(WADA_IS_TOPLEVEL ON)
else()
    set(WADA_IS_TOPLEVEL OFF)
endif()

# ---------------------------------------------------------------------------
# Wada platform (core, SQLite provider, runtime) comes from wada-c.
#
# wada-c owns the shared foundation: core, the SQLite provider, i18n, the
# single-instance lock and the vendored CUI toolkit. This repo only carries the
# Snap product on top of it.
# ---------------------------------------------------------------------------
set(WADA_C_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wada-c" CACHE PATH "Path to the wada-c checkout")
if(NOT EXISTS "${WADA_C_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "wada-c not found at ${WADA_C_DIR}. Run "
        "`git submodule update --init --recursive`, or pass -DWADA_C_DIR=<path>.")
endif()

# wada-c owns its own tests; do not build its apps or test suite here.
set(WADA_BUILD_APPS OFF CACHE BOOL "Build Wada apps and examples" FORCE)
set(WADA_BUILD_TESTS OFF CACHE BOOL "Build Wada tests" FORCE)
add_subdirectory("${WADA_C_DIR}" "${CMAKE_BINARY_DIR}/wada-c" EXCLUDE_FROM_ALL)

option(WADA_BUILD_SNAP "Build Wada Snap desktop utility" ON)
option(WADA_PANE_TESTS "Build Wada Snap tests" ${WADA_IS_TOPLEVEL})

# ---------------------------------------------------------------------------
# Portable pure-C Wada Snap core (no AppKit, no CUI)
# ---------------------------------------------------------------------------
add_library(wada_snap_core STATIC
    src/snap/snap_layout.c
    src/snap/snap_drag.c
    src/snap/snap_group.c
)
target_include_directories(wada_snap_core PUBLIC src/snap)
target_link_libraries(wada_snap_core PUBLIC wada_core)
if(MSVC)
    target_compile_options(wada_snap_core PRIVATE /W4)
else()
    target_compile_options(wada_snap_core PRIVATE -Wall -Wextra)
endif()

# ---------------------------------------------------------------------------
# macOS Wada Snap application bundle
# ---------------------------------------------------------------------------
if(APPLE AND WADA_BUILD_SNAP)
    set(WADA_SNAP_BUNDLE_ID "dev.wadalabs.wada-snap" CACHE STRING "Bundle identifier for Wada Snap")
    set(WADA_SNAP_VERSION "${PROJECT_VERSION}")
    set(WADA_SNAP_PLIST "${CMAKE_CURRENT_BINARY_DIR}/WadaSnap-Info.plist")
    configure_file(src/snap/macos/Info.plist.in "${WADA_SNAP_PLIST}" @ONLY)

    add_library(wada_snap_storage STATIC
        src/snap/macos/snap_storage.m
    )
    target_include_directories(wada_snap_storage PUBLIC src/snap src/snap/macos)
    target_compile_options(wada_snap_storage PRIVATE -fobjc-arc -Wall -Wextra)
    target_link_libraries(wada_snap_storage PUBLIC wada_snap_core wada_runtime
                                                  "-framework Foundation" "-framework Security")

    set(WADA_SNAP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/src/snap/macos/AppIcon.icns")
    set_source_files_properties("${WADA_SNAP_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")

    add_executable(wada_snap MACOSX_BUNDLE
        src/snap/snap_i18n.c
        src/snap/macos/main.m
        src/snap/macos/snap_agent.m
        src/snap/macos/snap_windows.m
        src/snap/macos/snap_input.m
        src/snap/macos/snap_hotkeys.m
        src/snap/macos/snap_cui_view.m
        src/snap/macos/snap_overlay.m
        src/snap/macos/snap_preview.m
        src/snap/macos/snap_settings.m
        src/snap/macos/snap_settings_canvas.m
        "${WADA_SNAP_ICON}"
    )
    set_target_properties(wada_snap PROPERTIES
        OUTPUT_NAME "Wada Snap"
        MACOSX_BUNDLE_INFO_PLIST "${WADA_SNAP_PLIST}"
    )
    target_include_directories(wada_snap PRIVATE src/snap src/snap/macos)
    target_compile_definitions(wada_snap PRIVATE WADA_SNAP_VERSION_STRING="${WADA_SNAP_VERSION}")
    target_compile_options(wada_snap PRIVATE
        $<$<COMPILE_LANGUAGE:OBJC>:-fobjc-arc>
        -Wall -Wextra
    )
    target_link_libraries(wada_snap PRIVATE
        wada_snap_core
        wada_snap_storage
        wada_runtime
        "-framework Cocoa"
        "-framework Carbon"
        "-framework ApplicationServices"
        "-framework CoreGraphics"
        "-framework QuartzCore"
        "-framework ServiceManagement"
    )
elseif(WIN32 AND WADA_BUILD_SNAP)
    set(WADA_SNAP_VERSION "${PROJECT_VERSION}")
    set(WADA_SNAP_FILEVERSION
        "${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0")
    set(WADA_SNAP_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/src/snap/win32/wada_snap.manifest")
    set(WADA_SNAP_ICON_ICO "${CMAKE_CURRENT_SOURCE_DIR}/src/snap/win32/app.ico")
    configure_file(
        src/snap/win32/wada_snap.rc.in
        "${CMAKE_CURRENT_BINARY_DIR}/wada_snap.rc"
        @ONLY)

    add_library(wada_snap_storage STATIC
        src/snap/win32/snap_storage.c
    )
    target_include_directories(wada_snap_storage PUBLIC src/snap src/snap/win32)
    if(MSVC)
        target_compile_options(wada_snap_storage PRIVATE /W4)
    else()
        target_compile_options(wada_snap_storage PRIVATE -Wall -Wextra)
    endif()
    target_link_libraries(wada_snap_storage PUBLIC wada_snap_core wada_runtime bcrypt shell32 ole32 uuid)

    add_executable(wada_snap WIN32
        src/snap/snap_i18n.c
        src/snap/win32/main.c
        src/snap/win32/snap_agent.c
        src/snap/win32/snap_windows.c
        src/snap/win32/snap_input.c
        src/snap/win32/snap_hotkeys.c
        src/snap/win32/snap_cui_window.c
        src/snap/win32/snap_overlay.c
        src/snap/win32/snap_preview.c
        src/snap/win32/snap_settings.c
        src/snap/win32/snap_settings_canvas.c
        "${CMAKE_CURRENT_BINARY_DIR}/wada_snap.rc"
    )
    set_target_properties(wada_snap PROPERTIES
        OUTPUT_NAME "Wada Snap"
    )
    target_include_directories(wada_snap PRIVATE src/snap src/snap/win32)
    target_compile_definitions(wada_snap PRIVATE
        WADA_SNAP_VERSION_STRING="${WADA_SNAP_VERSION}"
        UNICODE
        _UNICODE
    )
    if(MSVC)
        target_compile_options(wada_snap PRIVATE /W4)
        target_link_options(wada_snap PRIVATE /ENTRY:mainCRTStartup /STACK:8388608)
    else()
        target_compile_options(wada_snap PRIVATE -Wall -Wextra)
        target_link_options(wada_snap PRIVATE -mwindows -Wl,--stack,8388608)
    endif()
    target_link_libraries(wada_snap PRIVATE
        wada_snap_core
        wada_snap_storage
        wada_runtime
        # GetFileVersionInfoW / VerQueryValueW live in version.dll; MSVC and
        # MinGW both resolve the bare name to the import library.
        version
    )
endif()

# ---------------------------------------------------------------------------
# Automated tests
# ---------------------------------------------------------------------------
if(WADA_PANE_TESTS)
    enable_testing()

    # Portable Snap C tests (no AppKit)
    add_executable(snap_layout_tests tests/test_snap_layout.c)
    target_link_libraries(snap_layout_tests PRIVATE wada_snap_core)
    target_compile_options(snap_layout_tests PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    add_test(NAME snap_layout COMMAND snap_layout_tests)

    add_executable(snap_drag_tests tests/test_snap_drag.c)
    target_link_libraries(snap_drag_tests PRIVATE wada_snap_core)
    target_compile_options(snap_drag_tests PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    add_test(NAME snap_drag COMMAND snap_drag_tests)

    add_executable(snap_group_tests tests/test_snap_group.c)
    target_link_libraries(snap_group_tests PRIVATE wada_snap_core)
    target_compile_options(snap_group_tests PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    add_test(NAME snap_group COMMAND snap_group_tests)

    if(APPLE AND WADA_BUILD_SNAP)
        add_executable(snap_storage_tests tests/test_snap_storage.m)
        target_compile_options(snap_storage_tests PRIVATE -fobjc-arc -Wall -Wextra -UNDEBUG)
        target_link_libraries(snap_storage_tests PRIVATE wada_snap_storage wada_sqlite)
        add_test(NAME snap_storage COMMAND snap_storage_tests)
    elseif(WIN32 AND WADA_BUILD_SNAP)
        add_executable(snap_storage_tests tests/test_snap_storage_win32.c)
        if(MSVC)
            target_compile_options(snap_storage_tests PRIVATE /W4 /UNDEBUG)
            target_link_options(snap_storage_tests PRIVATE /STACK:8388608)
        else()
            target_compile_options(snap_storage_tests PRIVATE -Wall -Wextra -UNDEBUG)
            target_link_options(snap_storage_tests PRIVATE -Wl,--stack,8388608)
        endif()
        target_link_libraries(snap_storage_tests PRIVATE wada_snap_storage wada_sqlite)
        add_test(NAME snap_storage COMMAND snap_storage_tests)
    endif()
endif()
