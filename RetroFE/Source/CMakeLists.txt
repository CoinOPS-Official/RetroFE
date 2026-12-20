cmake_minimum_required(VERSION 3.24)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()
if(POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif()

project (retrofe)

option(RETROFE_BUILD_TESTING "Build RetroFE's focused test executables" OFF)
if(RETROFE_BUILD_TESTING)
    enable_testing()
endif()

set(CMAKE_CXX_STANDARD 20) # Upgraded from 17 to support coroutines
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(RETROFE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(RETROFE_THIRD_PARTY_DIR "${RETROFE_DIR}/ThirdParty")
list(APPEND CMAKE_MODULE_PATH "${RETROFE_DIR}/CMake")

set(OPENHI2TXT_BUILD_CLI OFF CACHE BOOL "Build the OpenHi2txt command-line executable" FORCE)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    # OpenHi2txt supplies static zlib. FindZLIB prefers configuration-specific
    # cache entries over ZLIB_LIBRARY, so retire the old DLL import-library
    # selection before the subproject creates its ZLIB::ZLIB target.
    set(ZLIB_LIBRARY_RELEASE
        "${RETROFE_THIRD_PARTY_DIR}/openhi2txt/thirdparty/zlib-static/lib/msvc-x64-md/zs.lib"
        CACHE FILEPATH "Static zlib supplied by OpenHi2txt" FORCE)
    unset(ZLIB_LIBRARY_DEBUG CACHE)
endif()
add_subdirectory(
    "${RETROFE_THIRD_PARTY_DIR}/openhi2txt"
    "${CMAKE_BINARY_DIR}/openhi2txt"
)
if(MSVC)
    set_target_properties(openhi2txt PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL"
    )
    # Keep machine-wide vcpkg integration from injecting DLL-oriented zlib
    # headers/libraries into libchdr's explicitly configured static dependency.
    set_target_properties(chdr-static PROPERTIES
        VS_GLOBAL_VcpkgEnabled false
        VS_GLOBAL_VcpkgApplocalDeps false
    )
    target_compile_definitions(chdr-static PRIVATE ZLIB_STATIC)
endif()

##############################################################
# Versioning
# Refresh Git state and the build timestamp even when an existing header is present.
find_package(Git QUIET)
set(version_git_argument)
if(GIT_FOUND)
    # Visual Studio's build environment may have a different PATH from configure.
    set(version_git_argument "-DGIT_EXECUTABLE=${GIT_EXECUTABLE}")
endif()
add_custom_target(GenerateVersioningHeader ALL
    COMMAND ${CMAKE_COMMAND}
        "-DRETROFE_VERSION_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
        "-DRETROFE_VERSION_BINARY_DIR=${CMAKE_BINARY_DIR}"
        ${version_git_argument}
        -P "${RETROFE_DIR}/CMake/Versioning.cmake"
    BYPRODUCTS "${CMAKE_BINARY_DIR}/autogen/versioning.h"
    COMMENT "Generating versioning.h"
)
include_directories("${CMAKE_BINARY_DIR}/autogen")

##############################################################
# Setup some variables to help find external libraries
##############################################################

set(SQLITE3_ROOT "${RETROFE_THIRD_PARTY_DIR}/sqlite3")
set(QRCODEGEN_ROOT "${RETROFE_THIRD_PARTY_DIR}/qrcodegen")
set(CURL_ROOT "${RETROFE_THIRD_PARTY_DIR}/curl_x64-windows")
set(JSON_ROOT "${RETROFE_THIRD_PARTY_DIR}/json/single_include")
set(RAPIDXML_ROOT "${RETROFE_THIRD_PARTY_DIR}/rapidxml-1.17")
set(KISSFFT_ROOT "${RETROFE_THIRD_PARTY_DIR}/kissfft-131.1.0")

if(WIN32)


    set(ZLIB_ROOT "${RETROFE_THIRD_PARTY_DIR}/zlib13-dll")
    set(GSTREAMER_ROOT "C:/gstreamer/1.0/msvc_x86_64" CACHE STRING "location of where your gstreamer include and lib folders reside")
    set(GLIB2_ROOT "${GSTREAMER_ROOT}")

    # Set libusb paths
    set(LIBUSB_ROOT "${RETROFE_THIRD_PARTY_DIR}/libusb-1.0.30")
    include_directories("${LIBUSB_ROOT}/include")

    set(LIBSERIALPORT_ROOT "${RETROFE_THIRD_PARTY_DIR}/libserialport")
    include_directories("${LIBSERIALPORT_ROOT}")

endif()

if(WIN32)
    find_package(Glib2 REQUIRED)
    find_package(GStreamer REQUIRED)
    find_package(ZLIB REQUIRED)

elseif(APPLE)
    find_package(PkgConfig REQUIRED)
    find_package(Threads REQUIRED)
    find_package(CURL REQUIRED)
    find_package(ZLIB REQUIRED)
    find_library(COREFOUNDATION CoreFoundation REQUIRED)
    find_library(IOKIT IOKit REQUIRED)
    pkg_check_modules(GLIB2 REQUIRED glib-2.0 gobject-2.0 gthread-2.0)
    pkg_check_modules(GSTREAMER REQUIRED gstreamer-1.0 gstreamer-video-1.0 gstreamer-audio-1.0 gstreamer-app-1.0)
    pkg_check_modules(LIBUSB REQUIRED libusb-1.0)
    pkg_check_modules(LIBSERIALPORT REQUIRED libserialport)
    include_directories(${LIBUSB_INCLUDE_DIRS} ${LIBSERIALPORT_INCLUDE_DIRS})
    link_directories(${GLIB2_LIBRARY_DIRS} ${GSTREAMER_LIBRARY_DIRS} ${LIBUSB_LIBRARY_DIRS} ${LIBSERIALPORT_LIBRARY_DIRS})
    list(APPEND RETROFE_LIBRARIES ${GLIB2_LIBRARIES} ${GSTREAMER_LIBRARIES}
        ${LIBUSB_LIBRARIES} ${LIBSERIALPORT_LIBRARIES} CURL::libcurl ZLIB::ZLIB Threads::Threads)

else()
    include(FindPkgConfig)
    
    # Find necessary libraries using pkg-config
    pkg_search_module(ZLIB REQUIRED zlib)
    pkg_check_modules(GSTREAMER REQUIRED gstreamer-1.0 gstreamer-video-1.0 gstreamer-audio-1.0 gstreamer-app-1.0)
    pkg_check_modules(Glib2 REQUIRED glib-2.0 gobject-2.0 gthread-2.0 gmodule-2.0)
    pkg_search_module(LIBUSB REQUIRED libusb-1.0)
    pkg_check_modules(LIBEVDEV REQUIRED libevdev)
    pkg_check_modules(LIBUDEV  REQUIRED libudev)
    pkg_search_module(LIBSERIALPORT REQUIRED libserialport)
    pkg_search_module(LIBCURL REQUIRED libcurl)
    find_package(Threads REQUIRED)
    
    # Include directories for all found libraries
    include_directories(
        ${ZLIB_INCLUDE_DIRS}
        ${GSTREAMER_INCLUDE_DIRS}
        ${GLIB2_INCLUDE_DIRS}
        ${Threads_INCLUDE_DIRS}
        ${LIBUSB_INCLUDE_DIRS}
        ${LIBUSB_INCLUDE_DIR}
        ${LIBEVDEV_INCLUDE_DIRS}
        ${LIBUDEV_INCLUDE_DIRS}
        ${LIBSERIALPORT_INCLUDE_DIRS}
        ${LIBCURL_INCLUDE_DIRS}
    )
    
    # Link directories (optional, mostly handled by pkg-config)
    link_directories(
        ${ZLIB_LIBRARY_DIRS}
        ${GSTREAMER_LIBRARY_DIRS}
        ${GLIB2_LIBRARY_DIRS}
        ${LIBUSB_LIBRARY_DIRS}
        ${LIBEVDEV_LIBRARY_DIRS}
        ${LIBUDEV_LIBRARY_DIRS}
        ${LIBSERIALPORT_LIBRARY_DIRS}
        ${LIBCURL_LIBRARY_DIRS}
    )
    
    # Append the necessary libraries to be linked
    list(APPEND RETROFE_LIBRARIES
        ${ZLIB_LIBRARIES}
        ${GSTREAMER_LIBRARIES}
        ${GLIB2_LIBRARIES}
        ${CMAKE_DL_LIBS}
        ${CMAKE_THREAD_LIBS_INIT}
        ${LIBUSB_LIBRARIES}
        ${LIBEVDEV_LIBRARIES}
        ${LIBUDEV_LIBRARIES} 
        ${LIBSERIALPORT_LIBRARIES}
        ${LIBCURL_LIBRARIES}
    )
    add_definitions(${LIBEVDEV_CFLAGS_OTHER})
    endif()

set(RETROFE_INCLUDE_DIRS
    "${GLIB2_INCLUDE_DIRS}"
    "${GSTREAMER_INCLUDE_DIRS}"
    "${ZLIB_INCLUDE_DIRS}"
    "${QRCODEGEN_ROOT}"
    "${JSON_ROOT}"
    "${SQLITE3_ROOT}"
    "${KISSFFT_ROOT}"
    "/opt/homebrew/lib/glib-2.0/include"
)

if(WIN32)
    list(APPEND RETROFE_INCLUDE_DIRS "${LIBUSB_ROOT}/include" "${CURL_ROOT}/include")
endif()

# Link libusb library if on Windows
if(WIN32)
    set(RETROFE_LIBRARIES
    ${GLIB2_LIBRARIES}
    ${GSTREAMER_LIBRARIES}
    ${ZLIB_LIBRARIES}
)
    list(APPEND RETROFE_LIBRARIES "${LIBUSB_ROOT}/dll/libusb-1.0.lib")
    list(APPEND RETROFE_LIBRARIES 
        "${LIBSERIALPORT_ROOT}/lib/libserialport.lib"
        "dxgi.lib"
        "${CURL_ROOT}/lib/libcurl.lib"
    )
endif()

if(NOT WIN32)
    LIST(APPEND RETROFE_LIBRARIES ${CMAKE_DL_LIBS} ${CMAKE_THREAD_LIBS_INIT})
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/SDL3Dependencies.cmake")

set(RETROFE_HEADERS
	"${RETROFE_DIR}/Source/Collection/CollectionInfo.h"
	"${RETROFE_DIR}/Source/Collection/CollectionInfoBuilder.h"
	"${RETROFE_DIR}/Source/Collection/Item.h"
	"${RETROFE_DIR}/Source/Collection/MenuParser.h"
    "${RETROFE_DIR}/Source/Collection/PlaylistDirtyRegistry.h"
    "${RETROFE_DIR}/Source/Collection/PlaylistPath.h"
	"${RETROFE_DIR}/Source/Control/UserInput.h"
	"${RETROFE_DIR}/Source/Control/InputHandler.h"
	"${RETROFE_DIR}/Source/Control/GameControllerAxisHandler.h"
	"${RETROFE_DIR}/Source/Control/GameControllerButtonHandler.h"
	"${RETROFE_DIR}/Source/Control/JoyAxisHandler.h"
	"${RETROFE_DIR}/Source/Control/JoyButtonHandler.h"
	"${RETROFE_DIR}/Source/Control/JoyHatHandler.h"
	"${RETROFE_DIR}/Source/Control/KeyboardHandler.h"
	"${RETROFE_DIR}/Source/Control/MouseButtonHandler.h"
	"${RETROFE_DIR}/Source/Control/MouseAxisHandler.h"
	"${RETROFE_DIR}/Source/Control/TouchDragHandler.h"
    "${RETROFE_DIR}/Source/Control/Restrictor/Restrictor.h"
    "${RETROFE_DIR}/Source/Control/Restrictor/RestrictorManager.h"
    "${RETROFE_DIR}/Source/Control/Restrictor/ServoStikRestrictor.h"
    "${RETROFE_DIR}/Source/Control/Restrictor/TOSGRSRestrictor.h"
	"${RETROFE_DIR}/Source/Database/Configuration.h"
	"${RETROFE_DIR}/Source/Database/DB.h"
	"${RETROFE_DIR}/Source/Database/GlobalOpts.h"
    "${RETROFE_DIR}/Source/Database/GlobalHiScores.h"
    "${RETROFE_DIR}/Source/Database/HighScoreChange.h"
    "${RETROFE_DIR}/Source/Database/HighScoreView.h"
    "${RETROFE_DIR}/Source/Database/LocalHiScores.h"
    "${RETROFE_DIR}/Source/Execute/AttractMode.h"
    "${RETROFE_DIR}/Source/Execute/Input/InputMonitor.h"
    "${RETROFE_DIR}/Source/Execute/Input/SDLJoyStickScopeGuard.h"
    "${RETROFE_DIR}/Source/Execute/Input/IKeyboardBackend.h"
    "${RETROFE_DIR}/Source/Execute/Input/KeyboardBackendFactory.h"
    "${RETROFE_DIR}/Source/Execute/Launcher.h"
    "${RETROFE_DIR}/Source/Execute/MameSoftwareResolver.h"
    "${RETROFE_DIR}/Source/Execute/PatchExecutor.h"
    "${RETROFE_DIR}/Source/Execute/Platform/IProcessManager.h"
    "${RETROFE_DIR}/Source/Execute/Platform/Windows/WindowsProcessManager.h"
    "${RETROFE_DIR}/Source/Execute/Platform/Unix/UnixProcessManager.h"
    "${RETROFE_DIR}/Source/Execute/Util/RestrictorGuard.h"
	"${RETROFE_DIR}/Source/Graphics/Animate/Tween.h"
	"${RETROFE_DIR}/Source/Graphics/Animate/TweenTypes.h"
	"${RETROFE_DIR}/Source/Graphics/Animate/TweenSet.h"
	"${RETROFE_DIR}/Source/Graphics/Animate/Animation.h"
	"${RETROFE_DIR}/Source/Graphics/Animate/AnimationEvents.h"
	"${RETROFE_DIR}/Source/Graphics/ComponentItemBinding.h"
	"${RETROFE_DIR}/Source/Graphics/Component/Container.h"
	"${RETROFE_DIR}/Source/Graphics/Component/Component.h"
	"${RETROFE_DIR}/Source/Graphics/Component/Image.h"
	"${RETROFE_DIR}/Source/Graphics/Component/ImageBuilder.h"
	"${RETROFE_DIR}/Source/Graphics/Component/MusicPlayerComponent.h"
    "${RETROFE_DIR}/Source/Graphics/Component/ReloadableHiscores.h"
    "${RETROFE_DIR}/Source/Graphics/Component/LocalScorePagePlan.h"
    "${RETROFE_DIR}/Source/Graphics/Component/ReloadableGlobalHiscores.h"
	"${RETROFE_DIR}/Source/Graphics/Component/ReloadableMedia.h"
	"${RETROFE_DIR}/Source/Graphics/Component/ReloadableText.h"
	"${RETROFE_DIR}/Source/Graphics/Component/ReloadableScrollingText.h"
	"${RETROFE_DIR}/Source/Graphics/Component/ScrollingList.h"
	"${RETROFE_DIR}/Source/Graphics/Component/Text.h"
	"${RETROFE_DIR}/Source/Graphics/Component/VideoComponent.h"
	"${RETROFE_DIR}/Source/Graphics/Component/VideoBuilder.h"
	"${RETROFE_DIR}/Source/Graphics/Font.h"
	"${RETROFE_DIR}/Source/Graphics/FontCache.h"
	"${RETROFE_DIR}/Source/Graphics/PageBuilder.h"
	"${RETROFE_DIR}/Source/Graphics/Page.h"
	"${RETROFE_DIR}/Source/Menu/Menu.h"
	"${RETROFE_DIR}/Source/Sound/AudioBus.h"
	"${RETROFE_DIR}/Source/Sound/Sound.h"
    "${RETROFE_DIR}/Source/Sound/MusicPlayer.h"
    "${RETROFE_DIR}/Source/Sound/VuMeterDSP.h"
	"${RETROFE_DIR}/Source/Utility/Log.h"
    "${RETROFE_DIR}/Source/Utility/PayloadSync.h"
	"${RETROFE_DIR}/Source/Utility/ThreadPool.h"
	"${RETROFE_DIR}/Source/Utility/Utils.h"
    "${RETROFE_DIR}/Source/Utility/CrashHandler.h"
	"${RETROFE_DIR}/Source/Video/IVideo.h"
    "${RETROFE_DIR}/Source/Video/GlibLoop.h"
	"${RETROFE_DIR}/Source/Video/GStreamerVideo.h"
	"${RETROFE_DIR}/Source/Video/VideoFactory.h"
    "${RETROFE_DIR}/Source/Video/VideoPool.h"
   	"${RETROFE_DIR}/Source/Graphics/ComponentItemBindingBuilder.h"
	"${RETROFE_DIR}/Source/Graphics/ViewInfo.h"
	"${RETROFE_DIR}/Source/RetroFE.h"
	"${RETROFE_DIR}/Source/SDL.h"
    "${SQLITE3_ROOT}/sqlite3.h"
)

set(RETROFE_SOURCES
	"${RETROFE_DIR}/Source/Collection/CollectionInfo.cpp"
	"${RETROFE_DIR}/Source/Collection/CollectionInfoBuilder.cpp"
	"${RETROFE_DIR}/Source/Collection/Item.cpp"
    "${RETROFE_DIR}/Source/Collection/PlaylistDirtyRegistry.cpp"
	"${RETROFE_DIR}/Source/Collection/MenuParser.cpp"
	"${RETROFE_DIR}/Source/Control/UserInput.cpp"
	"${RETROFE_DIR}/Source/Control/GameControllerAxisHandler.cpp"
	"${RETROFE_DIR}/Source/Control/GameControllerButtonHandler.cpp"
	"${RETROFE_DIR}/Source/Control/JoyAxisHandler.cpp"
	"${RETROFE_DIR}/Source/Control/JoyButtonHandler.cpp"
	"${RETROFE_DIR}/Source/Control/JoyHatHandler.cpp"
	"${RETROFE_DIR}/Source/Control/KeyboardHandler.cpp"
	"${RETROFE_DIR}/Source/Control/MouseButtonHandler.cpp"
    "${RETROFE_DIR}/Source/Control/MouseAxisHandler.cpp"
	"${RETROFE_DIR}/Source/Control/TouchDragHandler.cpp"
    "${RETROFE_DIR}/Source/Control/Restrictor/Restrictor.cpp"
    "${RETROFE_DIR}/Source/Control/Restrictor/RestrictorManager.cpp"
    "${RETROFE_DIR}/Source/Control/Restrictor/ServoStikRestrictor.cpp"
    "${RETROFE_DIR}/Source/Control/Restrictor/TOSGRSRestrictor.cpp"
	"${RETROFE_DIR}/Source/Database/Configuration.cpp"
	"${RETROFE_DIR}/Source/Database/DB.cpp"
	"${RETROFE_DIR}/Source/Database/GlobalOpts.cpp"
    "${RETROFE_DIR}/Source/Database/GlobalHiScores.cpp"
    "${RETROFE_DIR}/Source/Database/HighScoreChange.cpp"
    "${RETROFE_DIR}/Source/Database/LocalHiScores.cpp"
	"${RETROFE_DIR}/Source/Database/MetadataDatabase.cpp"
    "${RETROFE_DIR}/Source/Execute/AttractMode.cpp"
    "${RETROFE_DIR}/Source/Execute/Input/InputMonitor.cpp"
    "${RETROFE_DIR}/Source/Execute/Input/Platform/KeyboardBackendLinux.cpp"
    "${RETROFE_DIR}/Source/Execute/Input/Platform/KeyboardBackendWindows.cpp"
    "${RETROFE_DIR}/Source/Execute/Input/Platform/KeyboardBackendMac.cpp"
    "${RETROFE_DIR}/Source/Execute/Launcher.cpp"
    "${RETROFE_DIR}/Source/Execute/MameSoftwareResolver.cpp"
    "${RETROFE_DIR}/Source/Execute/PatchExecutor.cpp"
    "${RETROFE_DIR}/Source/Execute/Platform/Windows/WindowsProcessManager.cpp"
    "${RETROFE_DIR}/Source/Execute/Platform/Unix/UnixProcessManager.cpp"
	"${RETROFE_DIR}/Source/Graphics/Font.cpp"
	"${RETROFE_DIR}/Source/Graphics/FontCache.cpp"
	"${RETROFE_DIR}/Source/Graphics/PageBuilder.cpp"
	"${RETROFE_DIR}/Source/Graphics/Page.cpp"
	"${RETROFE_DIR}/Source/Graphics/ViewInfo.cpp"
	"${RETROFE_DIR}/Source/Graphics/Animate/Animation.cpp"
	"${RETROFE_DIR}/Source/Graphics/Animate/AnimationEvents.cpp"
	"${RETROFE_DIR}/Source/Graphics/Animate/Tween.cpp"
	"${RETROFE_DIR}/Source/Graphics/Animate/TweenSet.cpp"
	"${RETROFE_DIR}/Source/Graphics/ComponentItemBindingBuilder.cpp"
	"${RETROFE_DIR}/Source/Graphics/ComponentItemBinding.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/Container.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/Component.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/Image.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/ImageBuilder.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/MusicPlayerComponent.cpp"
    "${RETROFE_DIR}/Source/Graphics/Component/ReloadableHiscores.cpp"
    "${RETROFE_DIR}/Source/Graphics/Component/LocalScorePagePlan.cpp"
    "${RETROFE_DIR}/Source/Graphics/Component/ReloadableGlobalHiscores.cpp"
  	"${RETROFE_DIR}/Source/Graphics/Component/Text.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/ReloadableMedia.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/ReloadableText.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/ReloadableScrollingText.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/ScrollingList.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/VideoBuilder.cpp"
	"${RETROFE_DIR}/Source/Graphics/Component/VideoComponent.cpp"
	"${RETROFE_DIR}/Source/Menu/Menu.cpp"
	"${RETROFE_DIR}/Source/Sound/AudioBus.cpp"
	"${RETROFE_DIR}/Source/Sound/Sound.cpp"
    "${RETROFE_DIR}/Source/Sound/MusicPlayer.cpp"
    "${RETROFE_DIR}/Source/Sound/VuMeterDSP.cpp"
	"${RETROFE_DIR}/Source/Utility/Log.cpp"
    "${RETROFE_DIR}/Source/Utility/PayloadSync.cpp"
	"${RETROFE_DIR}/Source/Utility/ThreadPool.cpp"
	"${RETROFE_DIR}/Source/Utility/Utils.cpp"
    "${RETROFE_DIR}/Source/Utility/PerformanceMonitor.cpp"
    "${RETROFE_DIR}/Source/Utility/CrashHandler.cpp"
    "${RETROFE_DIR}/Source/Video/GlibLoop.cpp"
	"${RETROFE_DIR}/Source/Video/GStreamerVideo.cpp"
	"${RETROFE_DIR}/Source/Video/VideoFactory.cpp"
    "${RETROFE_DIR}/Source/Video/VideoPool.cpp"
	"${RETROFE_DIR}/Source/Main.cpp"
	"${RETROFE_DIR}/Source/RetroFE.cpp"
	"${RETROFE_DIR}/Source/SDL.cpp"
    "${QRCODEGEN_ROOT}/qrcodegen.cpp"
    "${SQLITE3_ROOT}/sqlite3.c"
    "${KISSFFT_ROOT}/kiss_fft.c"
    "${KISSFFT_ROOT}/kiss_fftr.c"
)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

include_directories(${RETROFE_INCLUDE_DIRS})
include_directories(SYSTEM "${RAPIDXML_ROOT}")
set_source_files_properties("${SQLITE3_ROOT}/sqlite3.c" PROPERTIES COMPILE_FLAGS "-w")
list(REMOVE_ITEM RETROFE_SOURCES "${RETROFE_DIR}/Source/Main.cpp")
add_library(retrofe_core OBJECT ${RETROFE_SOURCES} ${RETROFE_HEADERS}
    Video/D3D11VideoInterop.cpp Video/D3D11VideoInterop.h)
add_dependencies(retrofe_core GenerateVersioningHeader)
if(UNIX AND NOT APPLE)
    option(RETROFE_ENABLE_GSTREAMER_GL "Enable Linux shared OpenGL video textures" ON)
    if(RETROFE_ENABLE_GSTREAMER_GL)
        pkg_check_modules(GST_GL QUIET IMPORTED_TARGET gstreamer-gl-1.0>=1.20)
        pkg_check_modules(GST_GL_EGL QUIET IMPORTED_TARGET gstreamer-gl-egl-1.0)
        pkg_check_modules(GST_GL_X11 QUIET IMPORTED_TARGET gstreamer-gl-x11-1.0)
        if(GST_GL_FOUND AND (GST_GL_EGL_FOUND OR GST_GL_X11_FOUND))
            target_sources(retrofe_core PRIVATE Video/GLVideoInterop.cpp Video/GLVideoInterop.h)
            target_link_libraries(retrofe_core PUBLIC PkgConfig::GST_GL)
            target_compile_definitions(retrofe_core PUBLIC RETROFE_HAVE_GST_GL)
            if(GST_GL_EGL_FOUND)
                target_link_libraries(retrofe_core PUBLIC PkgConfig::GST_GL_EGL)
                target_compile_definitions(retrofe_core PRIVATE RETROFE_GST_GL_EGL)
            endif()
            if(GST_GL_X11_FOUND)
                target_link_libraries(retrofe_core PUBLIC PkgConfig::GST_GL_X11)
                target_compile_definitions(retrofe_core PRIVATE RETROFE_GST_GL_X11)
            endif()
            message(STATUS "Linux GStreamer GL texture interop enabled")
        else()
            message(WARNING "GStreamer GL with EGL or X11 development packages not found; using CPU video upload")
        endif()
    endif()
    option(RETROFE_ENABLE_EGL_DMABUF "Use EGL DMA-BUF video import on Linux (opengles2)" ON)
    if(RETROFE_ENABLE_EGL_DMABUF)
        pkg_check_modules(EGL_DMA QUIET IMPORTED_TARGET gstreamer-video-1.0>=1.24 gstreamer-allocators-1.0 egl glesv2)
        if(EGL_DMA_FOUND)
            target_sources(retrofe_core PRIVATE Video/EGLVideoInterop.cpp Video/EGLVideoInterop.h)
            target_link_libraries(retrofe_core PUBLIC PkgConfig::EGL_DMA)
            target_compile_definitions(retrofe_core PUBLIC RETROFE_HAVE_EGL_DMABUF)
            message(STATUS "Linux EGL DMA-BUF video interop enabled (opengles2)")
        else()
            message(WARNING "EGL DMA-BUF dependencies unavailable; retaining GStreamer GL backend")
        endif()
    endif()
endif()
if(WIN32)
    find_library(GSTREAMER_D3D11_LIBRARY NAMES gstd3d11-1.0 HINTS "${GSTREAMER_ROOT}/lib" REQUIRED)
    target_link_libraries(retrofe_core PUBLIC ${GSTREAMER_D3D11_LIBRARY} d3d11 dxgi)
    option(RETROFE_ENABLE_GSTREAMER_VULKAN "Enable shared SDL/GStreamer Vulkan Video interop" OFF)
    option(RETROFE_GSTREAMER_VULKAN_QUEUE_LOCK_PATCHED
        "GStreamer Vulkan library and plugin include shared lock, queue isolation and playbin context patch" OFF)
    set(GSTREAMER_VULKAN_SOURCE_DIR "" CACHE PATH "GStreamer Vulkan gst-libs source directory (when not installed)")
    set(GSTREAMER_VULKAN_BUILD_DIR "" CACHE PATH "GStreamer Vulkan Meson build directory (when not installed)")
    if(RETROFE_ENABLE_GSTREAMER_VULKAN)
        if(NOT RETROFE_GSTREAMER_VULKAN_QUEUE_LOCK_PATCHED)
            message(FATAL_ERROR "Apply cmake/patches/gstreamer-vulkan-shared-queue-lock.patch to GStreamer 1.28.7, rebuild gstvulkan-1.0-0.dll and gstvulkan.dll, then set RETROFE_GSTREAMER_VULKAN_QUEUE_LOCK_PATCHED=ON")
        endif()
        find_package(Vulkan REQUIRED)
        find_path(GSTREAMER_VULKAN_INCLUDE_DIR gst/vulkan/vulkan.h
            HINTS "${GSTREAMER_ROOT}/include/gstreamer-1.0"
                "${GSTREAMER_VULKAN_SOURCE_DIR}/gst-libs")
        find_library(GSTREAMER_VULKAN_LIBRARY NAMES gstvulkan-1.0
            HINTS "${GSTREAMER_ROOT}/lib"
                "${GSTREAMER_VULKAN_BUILD_DIR}/gst-libs/gst/vulkan")
        if(NOT GSTREAMER_VULKAN_INCLUDE_DIR OR NOT GSTREAMER_VULKAN_LIBRARY)
            message(FATAL_ERROR "GStreamer Vulkan development headers/library are required")
        endif()
        target_sources(retrofe_core PRIVATE Video/VulkanVideoInterop.cpp Video/VulkanVideoInterop.h)
        target_include_directories(retrofe_core PRIVATE "${GSTREAMER_VULKAN_INCLUDE_DIR}"
            "${GSTREAMER_VULKAN_BUILD_DIR}/gst-libs")
        target_link_libraries(retrofe_core PUBLIC "${GSTREAMER_VULKAN_LIBRARY}" Vulkan::Vulkan)
        target_compile_definitions(retrofe_core PUBLIC RETROFE_HAVE_GST_VULKAN)
        message(STATUS "Windows GStreamer Vulkan Video interop enabled")
    endif()
    option(RETROFE_ENABLE_D3D12 "Enable native GStreamer 1.28+ D3D12 video interop" ON)
    if(RETROFE_ENABLE_D3D12)
        find_library(GSTREAMER_D3D12_LIBRARY NAMES gstd3d12-1.0 HINTS "${GSTREAMER_ROOT}/lib")
        file(STRINGS "${GSTREAMER_ROOT}/include/gstreamer-1.0/gst/gstversion.h" gst_minor_line
            REGEX "^#define GST_VERSION_MINOR")
        string(REGEX MATCH "[0-9]+" gst_minor "${gst_minor_line}")
        if(GSTREAMER_D3D12_LIBRARY AND gst_minor GREATER_EQUAL 28)
            target_sources(retrofe_core PRIVATE Video/D3D12VideoInterop.cpp Video/D3D12VideoInterop.h
                Video/WindowsVideoInterop.h)
            target_link_libraries(retrofe_core PUBLIC ${GSTREAMER_D3D12_LIBRARY} d3d12)
            target_compile_definitions(retrofe_core PUBLIC RETROFE_HAVE_D3D12)
            message(STATUS "Windows D3D12 video interop enabled")
        else()
            message(STATUS "GStreamer 1.28+ D3D12 SDK unavailable; retaining D3D11 interop")
        endif()
    endif()
    target_include_directories(retrofe_core PUBLIC "${GSTREAMER_ROOT}/lib/gstreamer-1.0/include")
    target_compile_definitions(retrofe_core PUBLIC GST_USE_UNSTABLE_API)
endif()
target_link_libraries(retrofe_core PUBLIC ${RETROFE_LIBRARIES}
    SDL3::SDL3 SDL3_image::SDL3_image SDL3_ttf::SDL3_ttf SDL3_mixer::SDL3_mixer openhi2txt::openhi2txt)
add_executable(retrofe "${RETROFE_DIR}/Source/Main.cpp")
add_dependencies(retrofe GenerateVersioningHeader)
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT retrofe)
target_link_libraries(retrofe PRIVATE retrofe_core)
option(RETROFE_ENABLE_FFMPEG "Build the optional FFmpeg video backend" OFF)
set(FFMPEG_ROOT "C:/ffmpeg" CACHE PATH "FFmpeg development SDK")
if(RETROFE_ENABLE_FFMPEG)
    # Cached find results must follow the selected SDK, including major upgrades.
    if(NOT DEFINED RETROFE_LAST_FFMPEG_ROOT OR NOT RETROFE_LAST_FFMPEG_ROOT STREQUAL FFMPEG_ROOT)
        unset(FFMPEG_INCLUDE_DIR CACHE)
        foreach(component avformat avcodec avutil swresample swscale)
            unset(FFMPEG_${component}_LIBRARY CACHE)
        endforeach()
    endif()
    set(RETROFE_LAST_FFMPEG_ROOT "${FFMPEG_ROOT}" CACHE INTERNAL "Last selected FFmpeg SDK" FORCE)
    find_path(FFMPEG_INCLUDE_DIR libavcodec/avcodec.h HINTS "${FFMPEG_ROOT}/include" REQUIRED)
    file(STRINGS "${FFMPEG_INCLUDE_DIR}/libavutil/version.h" ffmpeg_major_line REGEX "^#define LIBAVUTIL_VERSION_MAJOR +[0-9]+")
    string(REGEX MATCH "[0-9]+" ffmpeg_major "${ffmpeg_major_line}")
    if(ffmpeg_major LESS 60)
        message(FATAL_ERROR "The FFmpeg backend requires FFmpeg 8 or newer (libavutil 60+)")
    endif()
    foreach(component avformat avcodec avutil swresample swscale)
        find_library(FFMPEG_${component}_LIBRARY NAMES ${component} HINTS "${FFMPEG_ROOT}/lib" REQUIRED)
        target_link_libraries(retrofe_core PUBLIC ${FFMPEG_${component}_LIBRARY})
    endforeach()
    target_include_directories(retrofe_core PRIVATE "${FFMPEG_INCLUDE_DIR}")
    target_sources(retrofe_core PRIVATE Video/FFmpegVideo.cpp Video/FFmpegVideo.h Video/FFmpegDmaBuf.h)
    target_compile_definitions(retrofe_core PUBLIC RETROFE_HAVE_FFMPEG)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/StageRuntime.cmake")
retrofe_stage_runtime(retrofe)
if(RETROFE_BUILD_TESTING)
    if(UNIX AND NOT APPLE)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_test(NAME retrofe_openhi2txt_update_tests COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/Tests/test_openhi2txt_update.py")
    endif()
    add_test(NAME retrofe_versioning_tests COMMAND ${CMAKE_COMMAND}
        "-DVERSION_SCRIPT=${RETROFE_DIR}/CMake/Versioning.cmake"
        "-DVERSION_TEST_DIR=${CMAKE_BINARY_DIR}/versioning-tests"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/VersioningTests.cmake")
    if(WIN32)
        find_program(RETROFE_POWERSHELL NAMES pwsh powershell)
        if(RETROFE_POWERSHELL)
            add_test(NAME retrofe_openhi2txt_update_tests COMMAND "${RETROFE_POWERSHELL}"
                -NoProfile -File "${CMAKE_CURRENT_SOURCE_DIR}/Tests/OpenHi2TxtUpdateTests.ps1"
                -WorkDirectory "${CMAKE_BINARY_DIR}/openhi2txt-update-tests")
        endif()
    endif()
    if(WIN32 AND RETROFE_ENABLE_GSTREAMER_VULKAN)
        add_executable(retrofe_vulkan_context_smoke Tests/VulkanContextSmoke.cpp)
        target_include_directories(retrofe_vulkan_context_smoke PRIVATE
            "${GSTREAMER_VULKAN_INCLUDE_DIR}"
            "${GSTREAMER_VULKAN_BUILD_DIR}/gst-libs")
        target_link_libraries(retrofe_vulkan_context_smoke PRIVATE retrofe_core)
        retrofe_stage_runtime(retrofe_vulkan_context_smoke)
        add_test(NAME retrofe_vulkan_context_smoke_test
            COMMAND $<TARGET_FILE:retrofe_vulkan_context_smoke>)
        set_tests_properties(retrofe_vulkan_context_smoke_test PROPERTIES
            WORKING_DIRECTORY $<TARGET_FILE_DIR:retrofe_vulkan_context_smoke>)
        add_executable(retrofe_vulkan_interop_smoke Tests/VulkanInteropSmoke.cpp)
        target_include_directories(retrofe_vulkan_interop_smoke PRIVATE
            "${GSTREAMER_VULKAN_INCLUDE_DIR}"
            "${GSTREAMER_VULKAN_BUILD_DIR}/gst-libs")
        target_link_libraries(retrofe_vulkan_interop_smoke PRIVATE retrofe_core)
        retrofe_stage_runtime(retrofe_vulkan_interop_smoke)
        if(RETROFE_ENABLE_FFMPEG)
            add_executable(retrofe_ffmpeg_vulkan_interop_smoke
                Tests/FFmpegVulkanInteropSmoke.cpp)
            target_include_directories(retrofe_ffmpeg_vulkan_interop_smoke PRIVATE
                "${FFMPEG_INCLUDE_DIR}")
            target_link_libraries(retrofe_ffmpeg_vulkan_interop_smoke PRIVATE retrofe_core)
            retrofe_stage_runtime(retrofe_ffmpeg_vulkan_interop_smoke)
        endif()
    endif()
    add_test(NAME retrofe_startup_smoke_test COMMAND ${CMAKE_COMMAND}
        "-DRETROFE_EXECUTABLE=$<TARGET_FILE:retrofe>"
        "-DSTARTUP_FIXTURE_DIR=${CMAKE_BINARY_DIR}/startup-smoke-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/StartupSmoke.cmake")

    add_executable(retrofe_per_monitor_scaling_tests Tests/PerMonitorScalingTests.cpp)
    target_link_libraries(retrofe_per_monitor_scaling_tests PRIVATE retrofe_core)
    add_test(NAME retrofe_per_monitor_scaling_tests COMMAND retrofe_per_monitor_scaling_tests --software)
    set_tests_properties(retrofe_per_monitor_scaling_tests PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
    add_executable(retrofe_primary_asset_tests Tests/PrimaryAssetTests.cpp)
    target_link_libraries(retrofe_primary_asset_tests PRIVATE retrofe_core)
    add_test(NAME retrofe_primary_asset_tests COMMAND retrofe_primary_asset_tests)
    add_executable(retrofe_controller_slots_tests Tests/ControllerSlotsTests.cpp)
    add_test(NAME retrofe_controller_slots_tests COMMAND retrofe_controller_slots_tests)
    add_executable(retrofe_dmabuf_attribute_tests Tests/DmaBufAttributeTests.cpp)
    add_test(NAME retrofe_dmabuf_attribute_tests COMMAND retrofe_dmabuf_attribute_tests)

    add_executable(retrofe_page_traversal_benchmark Tests/PageTraversalBenchmark.cpp)

    add_executable(retrofe_performance_monitor_smoke Tests/PerformanceMonitorSmoke.cpp)
    target_link_libraries(retrofe_performance_monitor_smoke PRIVATE retrofe_core)
    retrofe_stage_runtime(retrofe_performance_monitor_smoke)

    add_executable(retrofe_text_benchmark Tests/TextRenderBenchmark.cpp)
    target_link_libraries(retrofe_text_benchmark PRIVATE retrofe_core)
    retrofe_stage_runtime(retrofe_text_benchmark)

    add_executable(retrofe_sdl3_smoke_tests Tests/Sdl3SmokeTests.cpp)
    target_link_libraries(retrofe_sdl3_smoke_tests PRIVATE retrofe_core)
    if(RETROFE_ENABLE_FFMPEG)
        target_include_directories(retrofe_sdl3_smoke_tests PRIVATE "${FFMPEG_INCLUDE_DIR}")
    endif()
    retrofe_stage_runtime(retrofe_sdl3_smoke_tests)
    add_test(NAME retrofe_sdl3_smoke_tests COMMAND retrofe_sdl3_smoke_tests "${RETROFE_DIR}/../Package/Environment/Common")
    if(WIN32)
        set_tests_properties(retrofe_sdl3_smoke_tests PROPERTIES ENVIRONMENT
            "GST_PLUGIN_PATH=$<TARGET_FILE_DIR:retrofe_sdl3_smoke_tests>/gst-plugins;GST_PLUGIN_SCANNER=$<TARGET_FILE_DIR:retrofe_sdl3_smoke_tests>/gst-plugin-scanner.exe;GST_PLUGIN_SYSTEM_PATH=$<TARGET_FILE_DIR:retrofe_sdl3_smoke_tests>/gst-plugins;GST_REGISTRY=${CMAKE_BINARY_DIR}/test-gst-pruned-registry.bin")
    endif()
    set_tests_properties(retrofe_sdl3_smoke_tests PROPERTIES RUN_SERIAL TRUE)
    if(UNIX AND NOT APPLE)
        # SDL_Quit clears hints; environment selection survives lifecycle tests.
        set_property(TEST retrofe_sdl3_smoke_tests APPEND PROPERTY ENVIRONMENT
            "SDL_VIDEO_DRIVER=dummy" "SDL_AUDIO_DRIVER=dummy")
    endif()
    add_executable(retrofe_content_spacing_runtime_tests Tests/ContentSpacingRuntimeTests.cpp)
    target_link_libraries(retrofe_content_spacing_runtime_tests PRIVATE retrofe_core)
    retrofe_stage_runtime(retrofe_content_spacing_runtime_tests)
    set_target_properties(retrofe_content_spacing_runtime_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>")
    add_executable(retrofe_content_spacing_tests Tests/ContentSpacingTests.cpp)
    add_test(NAME retrofe_content_spacing_tests COMMAND retrofe_content_spacing_tests)
    set_target_properties(retrofe_content_spacing_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>")
    add_executable(retrofe_collection_regression_tests Tests/CollectionRegressionTests.cpp)
    target_link_libraries(retrofe_collection_regression_tests PRIVATE retrofe_core)
    retrofe_stage_runtime(retrofe_collection_regression_tests)
    add_test(NAME retrofe_collection_regression_tests COMMAND retrofe_collection_regression_tests)
    if(RETROFE_ENABLE_FFMPEG)
        add_test(NAME retrofe_ffmpeg_smoke_tests COMMAND retrofe_sdl3_smoke_tests "${RETROFE_DIR}/../Package/Environment/Common")
        get_property(video_test_environment TEST retrofe_sdl3_smoke_tests PROPERTY ENVIRONMENT)
        set_tests_properties(retrofe_ffmpeg_smoke_tests PROPERTIES
            ENVIRONMENT "${video_test_environment};RETROFE_TEST_VIDEO_BACKEND=ffmpeg" RUN_SERIAL TRUE)
    endif()
    add_executable(retrofe_high_score_change_tests
        "${RETROFE_DIR}/Source/Database/HighScoreChange.cpp"
        "${RETROFE_DIR}/Source/Tests/HighScoreChangeTests.cpp"
    )
    add_test(NAME retrofe_high_score_change_tests COMMAND retrofe_high_score_change_tests)

    add_executable(retrofe_global_score_cache_tests Tests/GlobalScoreCacheTests.cpp)
    target_link_libraries(retrofe_global_score_cache_tests PRIVATE retrofe_core)
    retrofe_stage_runtime(retrofe_global_score_cache_tests)
    add_test(NAME retrofe_global_score_cache_tests COMMAND retrofe_global_score_cache_tests)

    add_executable(retrofe_mame_software_resolver_tests
        "${RETROFE_DIR}/Source/Execute/MameSoftwareResolver.cpp"
        "${RETROFE_DIR}/Source/Tests/MameSoftwareResolverTests.cpp"
    )
    add_test(NAME retrofe_mame_software_resolver_tests COMMAND retrofe_mame_software_resolver_tests)
    if(UNIX AND NOT APPLE)
        add_executable(retrofe_mame_exit_handoff_tests Tests/MameExitHandoffTests.cpp)
        target_link_libraries(retrofe_mame_exit_handoff_tests PRIVATE retrofe_core)
        retrofe_stage_runtime(retrofe_mame_exit_handoff_tests)
        add_test(NAME retrofe_mame_exit_handoff_tests COMMAND retrofe_mame_exit_handoff_tests)
        set_tests_properties(retrofe_mame_exit_handoff_tests PROPERTIES TIMEOUT 30)
    endif()
endif()

# Keep tests (including the subproject's tests) out of the deployable runtime.
foreach(test_target IN ITEMS retrofe_per_monitor_scaling_tests retrofe_primary_asset_tests retrofe_dmabuf_attribute_tests retrofe_sdl3_smoke_tests retrofe_high_score_change_tests
        retrofe_mame_exit_handoff_tests
        retrofe_global_score_cache_tests retrofe_performance_monitor_smoke
        retrofe_collection_regression_tests
        retrofe_text_benchmark retrofe_page_traversal_benchmark
        retrofe_vulkan_context_smoke retrofe_vulkan_interop_smoke
        retrofe_ffmpeg_vulkan_interop_smoke
        retrofe_mame_software_resolver_tests openhi2txt_xml_parser_tests
        openhi2txt_open_extension_tests openhi2txt_input_planner_tests
        openhi2txt_live_protocol_tests openhi2txt_identity_resolution_tests)
    if(TARGET ${test_target})
        set_target_properties(${test_target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>"
            PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>")
    endif()
endforeach()

if(APPLE)
    target_link_libraries(retrofe_core PUBLIC
        ${COREFOUNDATION}
        ${IOKIT}
        ${LIBUSB_LIBRARY}
        ${GLIB2_LIBRARIES}
        ${GSTREAMER_LIBRARIES}
        ${GSTREAMER_VIDEO_LIBRARIES}
    )
    
    # Set up macOS-specific properties
    set_target_properties(retrofe PROPERTIES OUTPUT_NAME "retrofe")
    set_target_properties(retrofe PROPERTIES LINKER_LANGUAGE CXX)
endif()

if(MSVC)
    set(CMAKE_DEBUG_POSTFIX "d")
    add_definitions(-D_CRT_SECURE_NO_DEPRECATE)
    add_definitions(-D_CRT_NONSTDC_NO_DEPRECATE)
    
    # Enable C++20 Strict Conformance so the __cplusplus macro reports correctly
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /Zc:__cplusplus /permissive-")

    # Base flags: Multi-core build, dynamic runtime
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /MP /WX-")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /MP /WX-")

    # Aggressive Release Optimizations
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /O2 /Oi /GL /Gw /Gy")
    set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} /O2 /Oi /GL /Gw /Gy")
    
    # Linker flags to support dead-code stripping and Link-Time Code Generation
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /LTCG /OPT:REF /OPT:ICF")

    set_target_properties(retrofe PROPERTIES LINK_FLAGS "/SUBSYSTEM:WINDOWS")
else()
    set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -g -O0 -Wall -ggdb")
    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -g -O0 -Wall -ggdb")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ipo_supported)
    if(ipo_supported)
        set_target_properties(retrofe PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
    else()
        message(WARNING "IPO / LTO is not supported by this compiler.")
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
        option(RETROFE_PORTABLE_X86 "Build for x86-64-v2 without requiring AVX" ON)
        if(RETROFE_PORTABLE_X86)
            set(retrofe_x86_flags "-march=x86-64-v2 -mtune=generic")
        else()
            set(retrofe_x86_flags "-march=x86-64-v2 -msse4.2 -mavx")
        endif()
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O3 ${retrofe_x86_flags} -Wall -Wextra -Wno-deprecated-declarations -funroll-loops")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3 ${retrofe_x86_flags} -Wall -Wextra -Wno-reorder -Wno-deprecated-declarations -funroll-loops")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        # Removed -ffast-math to protect Tween interpolation logic
        set(RETROFE_ARM_CPU "native" CACHE STRING "ARM CPU target (set explicitly when cross-compiling)")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O3 -mcpu=${RETROFE_ARM_CPU} -funroll-loops -fstrict-aliasing -Wall -Wextra -Wno-deprecated-declarations")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3 -mcpu=${RETROFE_ARM_CPU} -funroll-loops -fstrict-aliasing -Wall -Wextra -Wno-reorder -Wno-deprecated-declarations")
    endif()
    
    message(STATUS "Using C Flags: ${CMAKE_C_FLAGS}")
    message(STATUS "Using CXX Flags: ${CMAKE_CXX_FLAGS}")
endif()



install(TARGETS retrofe RUNTIME DESTINATION bin)
