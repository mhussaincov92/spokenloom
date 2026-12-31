cmake_minimum_required(VERSION 3.24)

project(Spokenloom
    VERSION 0.1.0
    DESCRIPTION "NVDA-first native Windows audiobook creator"
    LANGUAGES C CXX
)

if(NOT WIN32)
    message(FATAL_ERROR "Spokenloom is currently a native Windows application.")
endif()

enable_language(RC)

include(FetchContent)

# Build libopus into Spokenloom. The resulting application has no runtime
# dependency on a separately installed Opus DLL.
set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    opus
    GIT_REPOSITORY https://github.com/xiph/opus.git
    GIT_TAG v1.6
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(opus)

add_executable(Spokenloom WIN32
    src/main.cpp
    src/app/OptionsDialog.cpp
    src/speech/VoiceCatalog.cpp
    src/speech/Sapi5SpeechProvider.cpp
    src/audio/Mp3Encoder.cpp
    src/audio/OggOpusEncoder.cpp
    src/audio/Sapi5ToMp3.cpp
    src/audio/Sapi5ToOpus.cpp
    resources/Spokenloom.rc
)

target_include_directories(Spokenloom PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_features(Spokenloom PRIVATE cxx_std_20)

target_compile_definitions(Spokenloom PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(Spokenloom PRIVATE
    comctl32
    user32
    comdlg32
    ole32
    sapi
    windowsapp
    mf
    mfplat
    mfreadwrite
    mfuuid
    opus
)

if(MSVC)
    target_compile_options(Spokenloom PRIVATE
        /W4
        /permissive-
        /utf-8
        /EHsc
    )
endif()

set_target_properties(Spokenloom PROPERTIES
    OUTPUT_NAME "Spokenloom"
)

# Run the same OggOpusEncoder used by the application against real
# libopus, and validate the generated Ogg pages and checksums on Windows CI.
add_executable(SpokenloomOpusRuntimeProbe
    tests/OpusRuntimeProbe.cpp
    src/audio/OggOpusEncoder.cpp
)
target_include_directories(SpokenloomOpusRuntimeProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomOpusRuntimeProbe PRIVATE cxx_std_20)
target_compile_definitions(SpokenloomOpusRuntimeProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
target_link_libraries(SpokenloomOpusRuntimeProbe PRIVATE opus)
if(MSVC)
    target_compile_options(SpokenloomOpusRuntimeProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()

# This small console program runs the real Media Foundation MP3 encoder on
# Windows CI. It tests the same Mp3Encoder class used by the application,
# then inspects the installed MFT's accepted input/output media types.
add_executable(SpokenloomMp3RuntimeProbe
    tests/Mp3RuntimeProbe.cpp
    src/audio/Mp3Encoder.cpp
)

target_include_directories(SpokenloomMp3RuntimeProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_features(SpokenloomMp3RuntimeProbe PRIVATE cxx_std_20)

target_compile_definitions(SpokenloomMp3RuntimeProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(SpokenloomMp3RuntimeProbe PRIVATE
    ole32
    mf
    mfplat
    mfreadwrite
    mfuuid
)

if(MSVC)
    target_compile_options(SpokenloomMp3RuntimeProbe PRIVATE
        /W4
        /permissive-
        /utf-8
        /EHsc
    )
endif()
