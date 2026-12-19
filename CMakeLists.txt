cmake_minimum_required(VERSION 3.25)

project(VMSound VERSION 0.1.0 DESCRIPTION "Windows-first DAW foundation" LANGUAGES CXX)

option(VMSOUND_BUILD_TESTS "Build VM SOUND automated tests" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.12.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(nlohmann_json)

add_library(vmsound_core
    src/app/audio_application.cpp
    src/editor/timeline_layout.cpp
    src/core/application.cpp
    src/core/event_bus.cpp
    src/projects/project_codec.cpp
    src/projects/project_audio_graph_factory.cpp
    src/projects/project_media_asset_loader.cpp
    src/projects/project_store.cpp
    src/audio/audio_engine.cpp
    src/audio/audio_runtime_service.cpp
    src/audio/audio_input_recorder.cpp
    src/audio/pcm_conversion.cpp
    src/audio/polyphase_sinc_resampler.cpp
    src/audio/wav_decoder.cpp
    src/audio/aiff_decoder.cpp
    src/audio/audio_file_decoder.cpp
    src/audio/sha256.cpp
    src/audio/waveform_cache.cpp
    src/audio/waveform_analysis.cpp
    src/audio/waveform_viewport.cpp
    src/audio/waveform_geometry.cpp
    src/audio/waveform_analysis_service.cpp
    src/audio/clip_playback_processor.cpp
    src/audio/stereo_mixer.cpp
    src/audio/parametric_equalizer.cpp
    src/audio/stereo_compressor.cpp
    src/audio/audio_graph_processor.cpp
    src/audio/audio_timeline_track_processor.cpp
    src/export/wav_project_exporter.cpp
    src/platform/audio_backend_factory.cpp
)
add_library(VMSound::Core ALIAS vmsound_core)
target_include_directories(vmsound_core PUBLIC src)
target_link_libraries(vmsound_core PUBLIC nlohmann_json::nlohmann_json)
target_compile_features(vmsound_core PUBLIC cxx_std_20)

if(WIN32)
    option(VMSOUND_BUILD_DESKTOP_APP "Build the native VM SOUND Windows desktop application" ON)
    set(VMSOUND_WEBVIEW2_VERSION "1.0.4402.50" CACHE STRING "Pinned Microsoft WebView2 SDK version")

    if(VMSOUND_BUILD_DESKTOP_APP)
        set(VMSOUND_WEBVIEW2_ROOT "${CMAKE_BINARY_DIR}/_deps/webview2")
        set(VMSOUND_WEBVIEW2_HEADER "${VMSOUND_WEBVIEW2_ROOT}/build/native/include/WebView2.h")
        set(VMSOUND_WEBVIEW2_LOADER "${VMSOUND_WEBVIEW2_ROOT}/build/native/x64/WebView2LoaderStatic.lib")

        if(NOT EXISTS "${VMSOUND_WEBVIEW2_HEADER}" OR NOT EXISTS "${VMSOUND_WEBVIEW2_LOADER}")
            set(_webview2_package "${CMAKE_BINARY_DIR}/_deps/webview2-${VMSOUND_WEBVIEW2_VERSION}.nupkg")
            file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_deps")
            file(DOWNLOAD
                "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/${VMSOUND_WEBVIEW2_VERSION}"
                "${_webview2_package}"
                TLS_VERIFY ON
                SHOW_PROGRESS
                STATUS _webview2_download_status
            )
            list(GET _webview2_download_status 0 _webview2_download_code)
            if(NOT _webview2_download_code EQUAL 0)
                list(GET _webview2_download_status 1 _webview2_download_message)
                message(FATAL_ERROR "Unable to download the pinned WebView2 SDK: ${_webview2_download_message}")
            endif()
            file(ARCHIVE_EXTRACT INPUT "${_webview2_package}" DESTINATION "${VMSOUND_WEBVIEW2_ROOT}")
        endif()

        if(NOT EXISTS "${VMSOUND_WEBVIEW2_HEADER}" OR NOT EXISTS "${VMSOUND_WEBVIEW2_LOADER}")
            message(FATAL_ERROR "The WebView2 NuGet package does not contain the expected x64 native SDK files.")
        endif()

        add_executable(vmsound_desktop WIN32 src/platform/windows/vmsound_desktop_host.cpp)
        target_include_directories(vmsound_desktop PRIVATE "${VMSOUND_WEBVIEW2_ROOT}/build/native/include")
        target_link_libraries(vmsound_desktop PRIVATE
            VMSound::Core
            "${VMSOUND_WEBVIEW2_LOADER}"
            shlwapi shell32 ole32 uuid version
        )
        target_compile_definitions(vmsound_desktop PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        if(MSVC)
            target_compile_options(vmsound_desktop PRIVATE /W4 /permissive- /Zc:preprocessor /EHsc)
        endif()
        add_custom_command(TARGET vmsound_desktop POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/ui"
                "$<TARGET_FILE_DIR:vmsound_desktop>/ui"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${VMSOUND_WEBVIEW2_ROOT}/LICENSE.txt"
                "$<TARGET_FILE_DIR:vmsound_desktop>/THIRD-PARTY-WEBVIEW2-LICENSE.txt"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${VMSOUND_WEBVIEW2_ROOT}/NOTICE.txt"
                "$<TARGET_FILE_DIR:vmsound_desktop>/THIRD-PARTY-WEBVIEW2-NOTICE.txt"
            COMMENT "Copying the original VM SOUND UI assets and WebView2 notices beside the desktop executable"
        )
    endif()
endif()

if(WIN32)
    target_sources(vmsound_core PRIVATE
        src/platform/windows/wasapi_render_backend.cpp
    )
    target_link_libraries(vmsound_core PRIVATE ole32 uuid avrt propsys bcrypt)

    add_executable(vmsound_wasapi_smoke EXCLUDE_FROM_ALL tools/wasapi_smoke.cpp)
    target_link_libraries(vmsound_wasapi_smoke PRIVATE VMSound::Core)
    if(MSVC)
        target_compile_options(vmsound_wasapi_smoke PRIVATE /W4 /permissive- /Zc:preprocessor /EHsc)
    endif()

    add_executable(vmsound_wasapi_capture_smoke EXCLUDE_FROM_ALL tools/wasapi_capture_smoke.cpp)
    target_link_libraries(vmsound_wasapi_capture_smoke PRIVATE VMSound::Core)
    if(MSVC)
        target_compile_options(vmsound_wasapi_capture_smoke PRIVATE /W4 /permissive- /Zc:preprocessor /EHsc)
    endif()

    add_executable(vmsound_wav_playback_smoke EXCLUDE_FROM_ALL tools/wav_playback_smoke.cpp)
    target_link_libraries(vmsound_wav_playback_smoke PRIVATE VMSound::Core)
    if(MSVC)
        target_compile_options(vmsound_wav_playback_smoke PRIVATE /W4 /permissive- /Zc:preprocessor /EHsc)
    endif()
endif()

if(MSVC)
    target_compile_options(vmsound_core PRIVATE /W4 /permissive- /Zc:preprocessor /EHsc)
    target_compile_definitions(vmsound_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    target_compile_options(vmsound_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

if(VMSOUND_BUILD_TESTS)
    include(CTest)
    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.16.1
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(Catch2)

    add_executable(vmsound_tests
        tests/core_tests.cpp
        tests/temporary_directory_tests.cpp
        tests/project_tests.cpp
        tests/project_audio_graph_tests.cpp
        tests/project_media_asset_loader_tests.cpp
        tests/project_application_tests.cpp
        tests/audio_application_recording_tests.cpp
        tests/aiff_decoder_tests.cpp
        tests/sha256_tests.cpp
        tests/waveform_cache_tests.cpp
        tests/waveform_analysis_tests.cpp
        tests/waveform_viewport_tests.cpp
        tests/waveform_geometry_tests.cpp
        tests/waveform_analysis_service_tests.cpp
        tests/audio_tests.cpp
        tests/wasapi_audio_regression_tests.cpp
        tests/polyphase_sinc_resampler_tests.cpp
        tests/project_security_regression_tests.cpp
        tests/stereo_mixer_tests.cpp
        tests/parametric_equalizer_tests.cpp
        tests/stereo_compressor_tests.cpp
        tests/audio_graph_tests.cpp
        tests/audio_input_recorder_tests.cpp
        tests/clip_playback_tests.cpp
        tests/audio_timeline_tests.cpp
        tests/timeline_layout_tests.cpp
        tests/wav_project_exporter_tests.cpp
    )
    target_link_libraries(vmsound_tests PRIVATE VMSound::Core Catch2::Catch2WithMain)
    if(WIN32)
        target_link_libraries(vmsound_tests PRIVATE advapi32)
    endif()
    if(MSVC)
        target_compile_options(vmsound_tests PRIVATE /W4 /permissive- /Zc:preprocessor /EHsc)
    else()
        target_compile_options(vmsound_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()
    add_test(NAME vmsound_tests COMMAND vmsound_tests)
endif()
