cmake_minimum_required(VERSION 3.18)

# This should go before project declaration.
if (WIN32)
    message("[Aviateur] Using vcpkg in <$ENV{VCPKG_ROOT}>, which should be the vcpkg dir in which you have installed the dependency libs.")
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
endif ()

project(aviateur
        VERSION 0.4.7
        LANGUAGES C CXX)

if (APPLE)
    enable_language(OBJC OBJCXX)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Minimum macOS version")
    set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Target architectures")
endif ()

set(CMAKE_CXX_STANDARD 20)

if (APPLE)
    include(CheckCXXSourceCompiles)
    set(_saved_req_flags "${CMAKE_REQUIRED_FLAGS}")
    set(CMAKE_REQUIRED_FLAGS "-std=c++20")
    check_cxx_source_compiles("
        #include <thread>
        int main() {
            std::jthread t([](std::stop_token){});
            return 0;
        }
    " HAVE_STD_JTHREAD)
    set(CMAKE_REQUIRED_FLAGS "${_saved_req_flags}")
    if (NOT HAVE_STD_JTHREAD)
        string(APPEND CMAKE_CXX_FLAGS " -fexperimental-library")
        string(APPEND CMAKE_EXE_LINKER_FLAGS " -fexperimental-library")
    endif ()
endif ()

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

find_package(PkgConfig REQUIRED)

if (WIN32)
    pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)

    find_package(FFMPEG REQUIRED)
    find_package(unofficial-sodium CONFIG REQUIRED)
else ()
    pkg_check_modules(LIBAV REQUIRED IMPORTED_TARGET
            libavformat
            libavcodec
            libswresample
            libswscale
            libavutil
    )

    pkg_check_modules(LIBSODIUM REQUIRED IMPORTED_TARGET libsodium)
endif ()

if (APPLE)
    add_executable(${PROJECT_NAME} MACOSX_BUNDLE
            src/main.cpp
            src/gui_interface.cpp
            src/gui_interface.h
    )
    set(AVIATEUR_ASSETS_DEST "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets")
else ()
    add_executable(${PROJECT_NAME}
            src/main.cpp
            src/gui_interface.cpp
            src/gui_interface.h
    )
    set(AVIATEUR_ASSETS_DEST "$<TARGET_FILE_DIR:${PROJECT_NAME}>/assets")
endif ()

# Copy app-specific assets.
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets"
        "${AVIATEUR_ASSETS_DEST}"
)

# Enable SIMD FEC and expose single-source project version
target_compile_definitions(${PROJECT_NAME} PRIVATE
        AVIATEUR_VERSION_STR="${PROJECT_VERSION}"
        ZFEX_UNROLL_ADDMUL_SIMD=8
        ZFEX_USE_INTEL_SSSE3
        ZFEX_USE_ARM_NEON
        ZFEX_INLINE_ADDMUL
        ZFEX_INLINE_ADDMUL_SIMD
)

add_subdirectory(src/gui)
add_subdirectory(src/player)
add_subdirectory(src/wifi)

if (WIN32)
    string(APPEND CMAKE_CXX_FLAGS " /utf-8")
endif ()

add_subdirectory(3rd/devourer)
target_include_directories(${PROJECT_NAME} PRIVATE "3rd/devourer/src" "3rd/devourer/hal")

if (NOT DEFINED VECGUI_BUNDLE_ALL_FONTS)
    set(VECGUI_BUNDLE_ALL_FONTS OFF CACHE BOOL "Bundle all fallback and emoji fonts from assets/fonts")
endif ()
if (NOT DEFINED VECGUI_FONTS)
    set(VECGUI_FONTS "NotoSans-Regular.ttf;NotoSansSC-Regular.ttf" CACHE STRING "Font filenames under assets/fonts to bundle")
endif ()
add_subdirectory(3rd/vecgui)

vecgui_copy_assets(${PROJECT_NAME} "${AVIATEUR_ASSETS_DEST}")
if (APPLE)
    set(AVIATEUR_BUNDLE_ASSETS "${CMAKE_BINARY_DIR}/bin/aviateur.app/Contents/Resources/assets")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E remove_directory "${AVIATEUR_BUNDLE_ASSETS}/fonts"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${AVIATEUR_ASSETS_DEST}"
            "${AVIATEUR_BUNDLE_ASSETS}"
    )
endif ()

add_subdirectory(3rd/json)
target_include_directories(${PROJECT_NAME} PRIVATE "3rd/json/include")

add_subdirectory(3rd/LwIP-2.2.1)

add_subdirectory(3rd/mINI)
target_include_directories(${PROJECT_NAME} PRIVATE "3rd/mINI/src")

target_include_directories(${PROJECT_NAME} PRIVATE "3rd/miniaudio")

target_include_directories(${PROJECT_NAME} PRIVATE "src/wifi/wfb-ng/include")

if (WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE
            ${FFMPEG_LIBRARIES}
            ws2_32
            mswsock
            winhttp
            PkgConfig::LIBUSB
            unofficial-sodium::sodium
            devourer
            vecgui
            lwip
    )
elseif (APPLE)
    target_link_libraries(${PROJECT_NAME} PRIVATE
            PkgConfig::LIBAV
            PkgConfig::LIBSODIUM
            devourer
            vecgui
            lwip
            pcap
            "-framework Foundation"
            "-framework CoreAudio"
            "-framework AudioToolbox"
    )
else ()
    target_link_libraries(${PROJECT_NAME} PRIVATE
            PkgConfig::LIBAV
            PkgConfig::LIBSODIUM
            devourer
            vecgui
            lwip
            pcap
            ${CMAKE_DL_LIBS}
            pthread
    )
endif ()

# Deployment
if (APPLE)
    set(MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/assets/Info.plist.in")
    set(MACOSX_BUNDLE_GUI_IDENTIFIER "com.aviateur.app")
    set(MACOSX_BUNDLE_BUNDLE_NAME "Aviateur")
    set(MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
    set(MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
    set(MACOSX_BUNDLE_ICON_FILE "logo.icns")

    set_target_properties(${PROJECT_NAME} PROPERTIES
            MACOSX_BUNDLE_INFO_PLIST "${MACOSX_BUNDLE_INFO_PLIST}"
            MACOSX_BUNDLE_GUI_IDENTIFIER "${MACOSX_BUNDLE_GUI_IDENTIFIER}"
            MACOSX_BUNDLE_BUNDLE_NAME "${MACOSX_BUNDLE_BUNDLE_NAME}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${MACOSX_BUNDLE_BUNDLE_VERSION}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${MACOSX_BUNDLE_SHORT_VERSION_STRING}"
            MACOSX_BUNDLE_ICON_FILE "${MACOSX_BUNDLE_ICON_FILE}"
    )

    install(TARGETS ${PROJECT_NAME}
            BUNDLE DESTINATION .
            COMPONENT Runtime
    )

    install(FILES "${CMAKE_SOURCE_DIR}/assets/logo.icns"
            DESTINATION "aviateur.app/Contents/Resources"
            COMPONENT Runtime
    )

    include(InstallRequiredSystemLibraries)
    include(CPack)

    set(CPACK_PACKAGE_NAME "Aviateur")
    set(CPACK_PACKAGE_VENDOR "Aviateur")
    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Aviateur - OpenIPC FPV Ground Station")
    set(CPACK_PACKAGE_FILE_NAME "Aviateur-${PROJECT_VERSION}-macOS")
    set(CPACK_GENERATOR "DragNDrop")
    set(CPACK_DMG_VOLUME_NAME "Aviateur")
    set(CPACK_DMG_FORMAT "UDBZ")
    set(CPACK_DMG_DS_STORE_SETUP_SCRIPT "${CMAKE_SOURCE_DIR}/assets/dmg-setup.scpt")
endif ()
