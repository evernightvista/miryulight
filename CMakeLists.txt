cmake_minimum_required(VERSION 3.16)

project(miryulight VERSION 45.0.0 DESCRIPTION "System monitor for Linux desktops" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

include(GNUInstallDirs)

# Absolute path of the privileged helper. It is also compiled into the
# application and referenced from the polkit policy file.
set(MIRYULIGHT_KILL_HELPER_PATH "${CMAKE_INSTALL_FULL_LIBEXECDIR}/miryulight-kill")

option(MIRYULIGHT_USE_KF6 "Build against KDE Frameworks 6 when available" ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Concurrent DBus)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(FLATPAK QUIET IMPORTED_TARGET flatpak)
endif()

# KDE Frameworks 6 is the primary target. When it is not installed, the thin
# platform abstraction falls back to plain Qt so the project can still be built
# and tested (this is what happens on distributions that only ship KF5/Qt6).
set(MIRYULIGHT_KF6 FALSE)
if(MIRYULIGHT_USE_KF6)
    find_package(KF6CoreAddons QUIET)
    find_package(KF6Config QUIET)
    find_package(KF6I18n QUIET)
    find_package(KF6WidgetsAddons QUIET)
    find_package(KF6ColorScheme QUIET)
    if(TARGET KF6::CoreAddons AND TARGET KF6::Config AND TARGET KF6::I18n AND TARGET KF6::WidgetsAddons)
        set(MIRYULIGHT_KF6 TRUE)
        message(STATUS "miryulight: building with KDE Frameworks 6")
    else()
        message(STATUS "miryulight: KDE Frameworks 6 not found, building the Qt6 fallback")
    endif()
endif()

set(MIRYULIGHT_SOURCES
    src/main.cpp
    src/mainwindow.cpp
    src/format.cpp
    src/proc.cpp
    src/nvml.cpp
    src/processscanner.cpp
    src/disk.cpp
    src/graphs.cpp
    src/chunk.cpp
    src/pages/resourcespage.cpp
    src/pages/processespage.cpp
    src/pages/appspage.cpp
    src/pages/batterypage.cpp
    src/pages/storagepage.cpp
    src/pages/folderview.cpp
    src/pages/steamview.cpp
    src/pages/flatpakview.cpp
)

set(MIRYULIGHT_HEADERS
    src/platform.h
    src/mainwindow.h
    src/format.h
    src/proc.h
    src/nvml.h
    src/processscanner.h
    src/disk.h
    src/graphs.h
    src/chunk.h
    src/pages/resourcespage.h
    src/pages/processespage.h
    src/pages/appspage.h
    src/pages/batterypage.h
    src/pages/storagepage.h
    src/pages/folderview.h
    src/pages/steamview.h
    src/pages/flatpakview.h
)

if(MIRYULIGHT_KF6)
    list(APPEND MIRYULIGHT_SOURCES src/platform_kf6.cpp)
else()
    list(APPEND MIRYULIGHT_SOURCES src/platform_qt.cpp)
endif()

add_executable(miryulight ${MIRYULIGHT_SOURCES} ${MIRYULIGHT_HEADERS})

target_include_directories(miryulight PRIVATE src)

target_link_libraries(miryulight PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Concurrent
    Qt6::DBus
    ${CMAKE_DL_LIBS}
)

target_compile_definitions(miryulight PRIVATE
    MIRYULIGHT_VERSION="${PROJECT_VERSION}"
    MIRYULIGHT_LOCALEDIR="${CMAKE_INSTALL_FULL_LOCALEDIR}"
    MIRYULIGHT_KILL_HELPER="${MIRYULIGHT_KILL_HELPER_PATH}"
)

if(MIRYULIGHT_KF6)
    target_compile_definitions(miryulight PRIVATE MIRYULIGHT_USE_KF6=1)
    target_link_libraries(miryulight PRIVATE
        KF6::CoreAddons
        KF6::Config
        KF6::ConfigGui
        KF6::I18n
        KF6::WidgetsAddons
    )
    # KF6ColorScheme (KColorSchemeManager) installs the Plasma 6 color scheme —
    # including accent-color tinting — onto the application palette. It is
    # optional: when missing, accentColor() still works via KConfig and the
    # platform theme applies the scheme under a Plasma session.
    if(TARGET KF6::ColorScheme)
        target_compile_definitions(miryulight PRIVATE MIRYULIGHT_HAVE_COLORSCHEME=1)
        target_link_libraries(miryulight PRIVATE KF6::ColorScheme)
        message(STATUS "miryulight: KF6ColorScheme found, color scheme support enabled")
    else()
        message(STATUS "miryulight: KF6ColorScheme not found, accent color read via KConfig")
    endif()
endif()

if(TARGET PkgConfig::FLATPAK)
    target_compile_definitions(miryulight PRIVATE MIRYULIGHT_HAVE_FLATPAK=1)
    target_link_libraries(miryulight PRIVATE PkgConfig::FLATPAK)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
    target_compile_options(miryulight PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# Privileged helper. Ending a process owned by another user needs root, so the
# application asks polkit for permission through pkexec and then runs this small
# program, which re-validates the process start time before signalling it.
add_executable(miryulight-kill src/killhelper.cpp)
install(TARGETS miryulight-kill RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR})

install(TARGETS miryulight RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

install(FILES data/org.miryugaming.miryulight.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)

install(FILES data/miryulight.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)

# KDE command shortcut: kglobalacceld only scans $XDG_DATA_DIRS/kglobalaccel, so
# link the application's own desktop file there instead of shipping a second
# one. Ctrl+Shift+Esc then launches MiryuLight even when it is not running, and
# the shortcut stays editable in System Settings → Shortcuts.
install(CODE "
    set(base \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/share/kglobalaccel\")
    file(MAKE_DIRECTORY \"\${base}\")
    file(CREATE_LINK \"../applications/org.miryugaming.miryulight.desktop\" \"\${base}/org.miryugaming.miryulight.desktop\" SYMBOLIC)
    message(STATUS \"Created command shortcut link: \${base}/org.miryugaming.miryulight.desktop\")
")

# The action id doubles as the application's polkit identity. The helper path
# annotation lets pkexec show the translated message defined here instead of
# the generic "run this program as root" prompt.
configure_file(data/org.miryugaming.miryulight.policy.in
               "${CMAKE_CURRENT_BINARY_DIR}/org.miryugaming.miryulight.policy" @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/org.miryugaming.miryulight.policy"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/polkit-1/actions)

add_subdirectory(po)
