cmake_minimum_required(VERSION 3.16)
project(wada_pane C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(WADA_IS_TOPLEVEL ON)
else()
    set(WADA_IS_TOPLEVEL OFF)
endif()

if(APPLE OR WIN32)
    set(WADA_BUILD_SNAP_DEFAULT ON)
else()
    set(WADA_BUILD_SNAP_DEFAULT OFF)
endif()
option(WADA_BUILD_SNAP "Build Wada Snap desktop utility" ${WADA_BUILD_SNAP_DEFAULT})
option(WADA_BUILD_TESTS "Build Wada and Snap tests" ${WADA_IS_TOPLEVEL})

# ---------------------------------------------------------------------------
# Wada foundation (core, SQLite provider, shell + vendored CUI 1.4.0)
# ---------------------------------------------------------------------------

# The core: no third-party header, no UI, no Apple frameworks.
add_library(wada_core STATIC
    src/core/wada_err.c
    src/core/wada_id.c
    src/core/wada_log.c
    src/core/wada_records.c
    src/core/wada_scope.c
    src/core/wada_event.c
    src/core/wada_registry.c
)
target_include_directories(wada_core PUBLIC src/core)
if(MSVC)
    target_compile_options(wada_core PRIVATE /W4)
else()
    target_compile_options(wada_core PRIVATE -Wall -Wextra)
endif()

# SQLite provider: core never includes sqlite3.h.
add_library(wada_sqlite STATIC
    src/providers/sqlite/wada_store_sqlite.c
    vendor/sqlite/sqlite3.c
)
target_include_directories(wada_sqlite PUBLIC src/core src/providers/sqlite vendor/sqlite)
target_compile_definitions(wada_sqlite PRIVATE
    SQLITE_ENABLE_FTS5
    SQLITE_DQS=0
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_OMIT_DEPRECATED
    SQLITE_DEFAULT_WAL_SYNCHRONOUS=1
)
target_link_libraries(wada_sqlite PUBLIC wada_core)

# Shell: settings, i18n, instance lock, and vendored CUI amalgamation.
add_library(wada_shell STATIC
    src/shell/wada_app.c
    src/shell/wada_boot.c
    src/shell/wada_host.c
    src/shell/wada_i18n.c
    src/shell/wada_instance.c
    src/shell/wada_module.c
    src/shell/wada_settings.c
    src/shell/wada_settings_ui.c
    src/shell/wada_ui.c
    vendor/cui/cui.c
)
target_include_directories(wada_shell PUBLIC src/core src/shell vendor/cui)
target_link_libraries(wada_shell PUBLIC wada_core wada_sqlite)

if(WIN32)
    target_link_libraries(wada_shell PUBLIC user32 gdi32 opengl32 shell32 imm32 dwmapi comdlg32 ole32)
elseif(APPLE)
    enable_language(OBJC)
    set_source_files_properties(vendor/cui/cui.c PROPERTIES COMPILE_FLAGS "-x objective-c -fobjc-arc -D_DARWIN_C_SOURCE")
    target_link_libraries(wada_shell PUBLIC "-framework Cocoa" "-framework QuartzCore" "-framework OpenGL")
else()
    find_package(Threads REQUIRED)
    target_link_libraries(wada_shell PUBLIC X11 dl m Threads::Threads)
endif()

# ---------------------------------------------------------------------------
# Portable pure-C Wada Snap core (no AppKit, no CUI)
# ---------------------------------------------------------------------------
add_library(wada_snap_core STATIC
    src/snap/snap_layout.c
    src/snap/snap_drag.c
    src/snap/snap_group.c
)
target_include_directories(wada_snap_core PUBLIC src/snap src/core)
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
    set(WADA_SNAP_VERSION "0.2.0")
    set(WADA_SNAP_PLIST "${CMAKE_CURRENT_BINARY_DIR}/WadaSnap-Info.plist")
    configure_file(src/snap/macos/Info.plist.in "${WADA_SNAP_PLIST}" @ONLY)

    add_library(wada_snap_storage STATIC
        src/snap/macos/snap_storage.m
    )
    target_include_directories(wada_snap_storage PUBLIC src/snap src/snap/macos src/core src/shell)
    target_compile_options(wada_snap_storage PRIVATE -fobjc-arc -Wall -Wextra)
    target_link_libraries(wada_snap_storage PUBLIC wada_snap_core wada_shell "-framework Foundation" "-framework Security")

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
    target_include_directories(wada_snap PRIVATE src/snap src/snap/macos src/core src/shell vendor/cui)
    target_compile_definitions(wada_snap PRIVATE WADA_SNAP_VERSION_STRING="${WADA_SNAP_VERSION}")
    target_compile_options(wada_snap PRIVATE
        $<$<COMPILE_LANGUAGE:OBJC>:-fobjc-arc>
        -Wall -Wextra
    )
    target_link_libraries(wada_snap PRIVATE
        wada_snap_core
        wada_snap_storage
        wada_shell
        "-framework Cocoa"
        "-framework Carbon"
        "-framework ApplicationServices"
        "-framework CoreGraphics"
        "-framework QuartzCore"
        "-framework ServiceManagement"
    )
elseif(WIN32 AND WADA_BUILD_SNAP)
    set(WADA_SNAP_VERSION "0.2.0")

    add_library(wada_snap_storage STATIC
        src/snap/win32/snap_storage.c
    )
    target_include_directories(wada_snap_storage PUBLIC src/snap src/snap/win32 src/core src/shell)
    if(MSVC)
        target_compile_options(wada_snap_storage PRIVATE /W4)
    else()
        target_compile_options(wada_snap_storage PRIVATE -Wall -Wextra)
    endif()
    target_link_libraries(wada_snap_storage PUBLIC wada_snap_core wada_shell bcrypt shell32 ole32 uuid)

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
        src/snap/win32/wada_snap.rc
    )
    set_target_properties(wada_snap PROPERTIES
        OUTPUT_NAME "Wada Snap"
    )
    target_include_directories(wada_snap PRIVATE src/snap src/snap/win32 src/core src/shell vendor/cui)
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
        wada_shell
        user32
        gdi32
        shell32
        dwmapi
        comdlg32
        bcrypt
        ole32
        uuid
        version
    )
endif()

# ---------------------------------------------------------------------------
# Automated tests
# ---------------------------------------------------------------------------
if(WADA_BUILD_TESTS)
    enable_testing()

    # Foundation regression suites
    add_executable(wada_tests tests/test_core.c)
    target_link_libraries(wada_tests PRIVATE wada_core)
    add_test(NAME core COMMAND wada_tests)

    add_executable(wada_records_tests tests/test_records.c)
    target_link_libraries(wada_records_tests PRIVATE wada_sqlite)
    add_test(NAME records COMMAND wada_records_tests)

    add_executable(wada_store_tests tests/test_store.c)
    target_link_libraries(wada_store_tests PRIVATE wada_sqlite)
    add_test(NAME store COMMAND wada_store_tests)

    add_executable(wada_i18n_tests tests/test_i18n.c)
    target_link_libraries(wada_i18n_tests PRIVATE wada_shell)
    add_test(NAME i18n COMMAND wada_i18n_tests)

    add_executable(wada_instance_tests tests/test_instance.c)
    target_link_libraries(wada_instance_tests PRIVATE wada_shell)
    add_test(NAME instance COMMAND wada_instance_tests)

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

    if(WIN32)
        foreach(_t snap_layout_tests snap_drag_tests snap_group_tests)
            if(MSVC)
                target_link_options(${_t} PRIVATE /STACK:8388608)
            else()
                target_link_options(${_t} PRIVATE -Wl,--stack,8388608)
            endif()
        endforeach()
    endif()

    # macOS / Windows storage and JSON transfer tests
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
