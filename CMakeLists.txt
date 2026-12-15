cmake_minimum_required(VERSION 3.25)

project(VMSound VERSION 0.1.5 DESCRIPTION "Windows-first DAW foundation" LANGUAGES CXX)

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
    target_sources(vmsound_core PRIVATE
        src/platform/windows/wasapi_render_backend.cpp
        src/audio/media_foundation_decoder.cpp
    )
    target_link_libraries(vmsound_core PRIVATE
        ole32 uuid avrt propsys bcrypt mfplat mfreadwrite mfuuid)

    # WebView2 hosts the existing UI folder inside the native Windows app.
    # Pin the Release SDK and use its static loader; the Evergreen Runtime is
    # still a Windows prerequisite and is checked with a clear startup message.
    set(VMSOUND_WEBVIEW2_VERSION "1.0.4370.26")
    FetchContent_Declare(
        vmsound_webview2
        URL "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/${VMSOUND_WEBVIEW2_VERSION}"
        DOWNLOAD_NAME "Microsoft.Web.WebView2-${VMSOUND_WEBVIEW2_VERSION}.zip"
        URL_HASH SHA512=eb2faf9a00433ffd5879266242df494528f7c397df7622ffbaefd2c08437852832bea727446ba784ebf01861b958eac3a75e741ba30ff098d11bc02d5b9159e7
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_GetProperties(vmsound_webview2)
    if(NOT vmsound_webview2_POPULATED)
        FetchContent_Populate(vmsound_webview2)
    endif()

    if(CMAKE_GENERATOR_PLATFORM MATCHES "ARM64")
        set(VMSOUND_WEBVIEW2_ARCH "arm64")
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(VMSOUND_WEBVIEW2_ARCH "x64")
    else()
        set(VMSOUND_WEBVIEW2_ARCH "x86")
    endif()

    set(VMSOUND_WEBVIEW2_INCLUDE_DIR
        "${vmsound_webview2_SOURCE_DIR}/build/native/include")
    set(VMSOUND_WEBVIEW2_LOADER
        "${vmsound_webview2_SOURCE_DIR}/build/native/${VMSOUND_WEBVIEW2_ARCH}/WebView2LoaderStatic.lib")
    if(NOT EXISTS "${VMSOUND_WEBVIEW2_INCLUDE_DIR}/WebView2.h" OR
       NOT EXISTS "${VMSOUND_WEBVIEW2_LOADER}")
        message(FATAL_ERROR "The pinned WebView2 SDK is missing its native headers or static loader library.")
    endif()

    add_executable(vmsound WIN32 src/app/windows_main.cpp)
    target_include_directories(vmsound PRIVATE "${VMSOUND_WEBVIEW2_INCLUDE_DIR}")
    target_link_libraries(vmsound PRIVATE
        VMSound::Core
        "${VMSOUND_WEBVIEW2_LOADER}"
        ole32 shell32 shlwapi version comdlg32)
    target_compile_definitions(vmsound PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(vmsound PRIVATE /W4 /permissive- /Zc:preprocessor /EHsc)
    endif()
    add_custom_command(TARGET vmsound POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_SOURCE_DIR}/ui"
            "$<TARGET_FILE_DIR:vmsound>/ui"
        COMMENT "Copying VM SOUND UI resources beside the desktop executable"
        VERBATIM
    )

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
        tests/audio_file_decoder_tests.cpp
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
