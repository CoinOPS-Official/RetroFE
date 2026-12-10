function(retrofe_stage_runtime target)
    if(NOT WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/licenses/PicoSHA2"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../ThirdParty/picosha2/LICENSE"
                "$<TARGET_FILE_DIR:${target}>/licenses/PicoSHA2/LICENSE"
            VERBATIM)
        return()
    endif()
    # Plugins required by playback, visualizers, filters and hardware decoding.
    set(gst_plugins app audioconvert audioparsers audioresample coreelements
        d3d11 d3d12 qsv isomp4 libav matroska playback typefindfunctions
        videoconvertscale videofilter videoparsersbad geometrictransform
        goom audiovisualizers avi wavparse ogg vorbis flac soup adaptivedemux2 icydemux id3demux apetag)
    set(runtime_dlls)
    set(gst_plugin_files)
    foreach(plugin IN LISTS gst_plugins)
        set(path "${GSTREAMER_ROOT}/lib/gstreamer-1.0/gst${plugin}.dll")
        if(NOT EXISTS "${path}")
            message(FATAL_ERROR "Required GStreamer plugin missing: ${path}")
        endif()
        list(APPEND runtime_dlls "${path}")
        list(APPEND gst_plugin_files "${path}")
    endforeach()
    foreach(library gstapp gstaudio gstpbutils gstvideo gthread)
        if(library STREQUAL "gthread")
            list(APPEND runtime_dlls "${GSTREAMER_ROOT}/bin/gthread-2.0-0.dll")
        else()
            list(APPEND runtime_dlls "${GSTREAMER_ROOT}/bin/${library}-1.0-0.dll")
        endif()
    endforeach()
    set(runtime_dirs "${GSTREAMER_ROOT}/bin")
    set(runtime_licenses "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../ThirdParty/picosha2/LICENSE|licenses/PicoSHA2/LICENSE")
    if(RETROFE_ENABLE_GSTREAMER_VULKAN)
        set(GSTREAMER_VULKAN_RUNTIME_ROOT "" CACHE PATH "Staged GStreamer Vulkan runtime root")
        if(GSTREAMER_VULKAN_RUNTIME_ROOT)
            set(vulkan_plugin "${GSTREAMER_VULKAN_RUNTIME_ROOT}/lib/gstreamer-1.0/gstvulkan.dll")
        else()
            set(vulkan_plugin "${GSTREAMER_ROOT}/lib/gstreamer-1.0/gstvulkan.dll")
        endif()
        if(NOT EXISTS "${vulkan_plugin}")
            message(FATAL_ERROR "GStreamer Vulkan plugin missing: ${vulkan_plugin}")
        endif()
        list(APPEND runtime_dlls "${vulkan_plugin}")
        list(APPEND gst_plugin_files "${vulkan_plugin}")
        if(GSTREAMER_VULKAN_BUILD_DIR)
            # The Meson build contains only the Vulkan library; other codec
            # dependencies come from the matching installed GStreamer SDK.
            set(vulkan_library "${GSTREAMER_VULKAN_BUILD_DIR}/gst-libs/gst/vulkan/gstvulkan-1.0-0.dll")
        else()
            set(vulkan_library "${GSTREAMER_ROOT}/bin/gstvulkan-1.0-0.dll")
        endif()
        if(NOT EXISTS "${vulkan_library}")
            message(FATAL_ERROR "GStreamer Vulkan library missing: ${vulkan_library}")
        endif()
        list(APPEND runtime_dlls "${vulkan_library}")
        get_filename_component(vulkan_library_dir "${vulkan_library}" DIRECTORY)
        list(APPEND runtime_dirs "${vulkan_library_dir}")
    endif()
    if(RETROFE_ENABLE_FFMPEG)
        list(PREPEND runtime_dirs "${FFMPEG_ROOT}/bin")
        file(GLOB ffmpeg_dlls "${FFMPEG_ROOT}/bin/avcodec-*.dll" "${FFMPEG_ROOT}/bin/avformat-*.dll"
            "${FFMPEG_ROOT}/bin/avutil-*.dll" "${FFMPEG_ROOT}/bin/swresample-*.dll" "${FFMPEG_ROOT}/bin/swscale-*.dll")
        list(APPEND runtime_dlls ${ffmpeg_dlls})
        foreach(notice LICENSE.txt LICENSE)
            if(EXISTS "${FFMPEG_ROOT}/${notice}")
                list(APPEND runtime_licenses "${FFMPEG_ROOT}/${notice}|licenses/FFmpeg/${notice}")
            endif()
        endforeach()
    endif()
    foreach(package SDL3 SDL3_image SDL3_ttf SDL3_mixer)
        get_target_property(location ${package}::${package} IMPORTED_LOCATION)
        if(location)
            get_filename_component(dll_dir "${location}" DIRECTORY)
            # SDL codec DLLs can be loaded dynamically rather than imported.
            file(GLOB codec_dlls "${dll_dir}/*.dll" "${dll_dir}/optional/*.dll")
            list(APPEND runtime_dlls ${codec_dlls})
            list(APPEND runtime_dirs "${dll_dir}" "${dll_dir}/optional")
        endif()
        # Official VC archives keep redistribution notices at their root and
        # beside optional codec DLLs. Retain relative paths to avoid collisions.
        if(DEFINED ${package}_DIR)
            get_filename_component(package_root "${${package}_DIR}/.." ABSOLUTE)
            file(GLOB_RECURSE notices LIST_DIRECTORIES FALSE
                "${package_root}/LICENSE*" "${package_root}/COPYING*")
            foreach(notice IN LISTS notices)
                file(RELATIVE_PATH relative "${package_root}" "${notice}")
                list(APPEND runtime_licenses "${notice}|licenses/${package}/${relative}")
            endforeach()
        endif()
    endforeach()
    file(GLOB other_dlls "${CURL_ROOT}/bin/*.dll" "${ZLIB_ROOT}/*.dll"
        "${CURL_ROOT}/tools/curl/zlib1.dll"
        "${LIBUSB_ROOT}/dll/*.dll" "${LIBSERIALPORT_ROOT}/bin/*.dll"
        "${LIBSERIALPORT_ROOT}/*.dll")
    list(APPEND runtime_dlls ${other_dlls})
    foreach(dll IN LISTS other_dlls)
        get_filename_component(dir "${dll}" DIRECTORY)
        list(APPEND runtime_dirs "${dir}")
    endforeach()
    set(scanner "${GSTREAMER_ROOT}/libexec/gstreamer-1.0/gst-plugin-scanner.exe")
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/PruneRuntime.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/PruneRuntime.cmake" @ONLY)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} "-DOUTPUT_DIR=$<TARGET_FILE_DIR:${target}>"
            "-DRUNTIME_EXECUTABLE=$<TARGET_FILE:${target}>"
            "-DREMOVE_LEGACY_TESTS=$<STREQUAL:${target},retrofe>"
            "-DEXTRA_FILES=$<TARGET_RUNTIME_DLLS:${target}>"
            -P "${CMAKE_CURRENT_BINARY_DIR}/PruneRuntime.cmake"
        VERBATIM)
endfunction()
