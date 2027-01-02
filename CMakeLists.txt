cmake_minimum_required(VERSION 3.24)

project(Spokenloom
    VERSION 0.1.0
    DESCRIPTION "NVDA-first native Windows audiobook creator"
    LANGUAGES C CXX
)

include(CTest)

option(SPOKENLOOM_ENABLE_LONG_STRESS_TESTS
    "Register long-running mutation and audio soak tests with CTest"
    OFF
)

if(NOT WIN32)
    message(FATAL_ERROR "Spokenloom is currently a native Windows application.")
endif()

enable_language(RC)

option(SPOKENLOOM_ENABLE_PDFIUM
    "Bundle the local PDFium text reader into the Spokenloom executable"
    ON
)

include(FetchContent)

# Pin the upstream Windows x64 PDFium binary and validate its checksum.
# Embed the DLL and all supplied notice text into the single executable.
if(SPOKENLOOM_ENABLE_PDFIUM)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "Bundled PDFium is currently configured for Windows x64 only.")
    endif()

    set(SPOKENLOOM_PDFIUM_RELEASE "chromium/8244")
    set(SPOKENLOOM_PDFIUM_URL
        "https://github.com/bblanchon/pdfium-binaries/releases/download/chromium/8244/pdfium-win-x64.tgz")
    set(SPOKENLOOM_PDFIUM_SHA256
        "10b05c6add7e0cdc5d675321b794215356c3ec48bff410c673d62a83538b798b")
    set(SPOKENLOOM_PDFIUM_ARCHIVE "${CMAKE_BINARY_DIR}/_deps/pdfium-win-x64.tgz")
    set(SPOKENLOOM_PDFIUM_DIR "${CMAKE_BINARY_DIR}/_deps/pdfium-win-x64")
    set(SPOKENLOOM_PDFIUM_DLL "${SPOKENLOOM_PDFIUM_DIR}/bin/pdfium.dll")

    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_deps")
    if(NOT EXISTS "${SPOKENLOOM_PDFIUM_ARCHIVE}")
        file(DOWNLOAD
            "${SPOKENLOOM_PDFIUM_URL}"
            "${SPOKENLOOM_PDFIUM_ARCHIVE}"
            EXPECTED_HASH "SHA256=${SPOKENLOOM_PDFIUM_SHA256}"
            TLS_VERIFY ON
            SHOW_PROGRESS
            STATUS SPOKENLOOM_PDFIUM_DOWNLOAD_STATUS)
        list(GET SPOKENLOOM_PDFIUM_DOWNLOAD_STATUS 0 SPOKENLOOM_PDFIUM_DOWNLOAD_CODE)
        if(NOT SPOKENLOOM_PDFIUM_DOWNLOAD_CODE EQUAL 0)
            list(GET SPOKENLOOM_PDFIUM_DOWNLOAD_STATUS 1 SPOKENLOOM_PDFIUM_DOWNLOAD_MESSAGE)
            message(FATAL_ERROR "Could not download the pinned PDFium package: ${SPOKENLOOM_PDFIUM_DOWNLOAD_MESSAGE}")
        endif()
    endif()

    file(SHA256 "${SPOKENLOOM_PDFIUM_ARCHIVE}" SPOKENLOOM_PDFIUM_ACTUAL_SHA256)
    if(NOT SPOKENLOOM_PDFIUM_ACTUAL_SHA256 STREQUAL SPOKENLOOM_PDFIUM_SHA256)
        file(REMOVE "${SPOKENLOOM_PDFIUM_ARCHIVE}")
        message(FATAL_ERROR "The cached PDFium archive failed its SHA-256 check. Remove build/_deps/pdfium-win-x64.tgz and configure again.")
    endif()

    if(NOT EXISTS "${SPOKENLOOM_PDFIUM_DLL}")
        file(REMOVE_RECURSE "${SPOKENLOOM_PDFIUM_DIR}")
        file(MAKE_DIRECTORY "${SPOKENLOOM_PDFIUM_DIR}")
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E tar xzf "${SPOKENLOOM_PDFIUM_ARCHIVE}"
            WORKING_DIRECTORY "${SPOKENLOOM_PDFIUM_DIR}"
            RESULT_VARIABLE SPOKENLOOM_PDFIUM_EXTRACT_RESULT)
        if(NOT SPOKENLOOM_PDFIUM_EXTRACT_RESULT EQUAL 0 OR
           NOT EXISTS "${SPOKENLOOM_PDFIUM_DLL}")
            message(FATAL_ERROR "The pinned PDFium archive did not contain bin/pdfium.dll.")
        endif()
    endif()

    if(NOT EXISTS "${SPOKENLOOM_PDFIUM_DIR}/LICENSE")
        message(FATAL_ERROR "The PDFium package is missing its main licence file.")
    endif()

    set(SPOKENLOOM_GENERATED_RESOURCES "${CMAKE_BINARY_DIR}/generated-resources")
    file(MAKE_DIRECTORY "${SPOKENLOOM_GENERATED_RESOURCES}")
    set(SPOKENLOOM_PDFIUM_NOTICES
        "${SPOKENLOOM_GENERATED_RESOURCES}/pdfium-third-party-notices.txt")
    file(READ "${SPOKENLOOM_PDFIUM_DIR}/LICENSE" SPOKENLOOM_PDFIUM_LICENSE)
    file(WRITE "${SPOKENLOOM_PDFIUM_NOTICES}"
        "Spokenloom includes PDFium release ${SPOKENLOOM_PDFIUM_RELEASE}.\n"
        "PDFium licence and bundled third-party notices:\n\n"
        "===== PDFium =====\n${SPOKENLOOM_PDFIUM_LICENSE}\n")

    file(GLOB_RECURSE SPOKENLOOM_PDFIUM_LICENSE_FILES
        LIST_DIRECTORIES FALSE "${SPOKENLOOM_PDFIUM_DIR}/licenses/*")
    list(SORT SPOKENLOOM_PDFIUM_LICENSE_FILES)
    foreach(SPOKENLOOM_PDFIUM_LICENSE_FILE IN LISTS SPOKENLOOM_PDFIUM_LICENSE_FILES)
        file(READ "${SPOKENLOOM_PDFIUM_LICENSE_FILE}" SPOKENLOOM_THIRD_PARTY_LICENSE)
        file(RELATIVE_PATH SPOKENLOOM_THIRD_PARTY_NAME
            "${SPOKENLOOM_PDFIUM_DIR}" "${SPOKENLOOM_PDFIUM_LICENSE_FILE}")
        file(APPEND "${SPOKENLOOM_PDFIUM_NOTICES}"
            "\n\n===== ${SPOKENLOOM_THIRD_PARTY_NAME} =====\n"
            "${SPOKENLOOM_THIRD_PARTY_LICENSE}")
    endforeach()

    file(TO_CMAKE_PATH "${SPOKENLOOM_PDFIUM_DLL}" SPOKENLOOM_PDFIUM_DLL_RC_PATH)
    file(TO_CMAKE_PATH "${SPOKENLOOM_PDFIUM_NOTICES}" SPOKENLOOM_PDFIUM_NOTICES_RC_PATH)
    file(TO_CMAKE_PATH
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app/resource.h"
        SPOKENLOOM_RESOURCE_HEADER_RC_PATH)
    set(SPOKENLOOM_PDFIUM_RC "${SPOKENLOOM_GENERATED_RESOURCES}/PdfiumResources.rc")
    file(WRITE "${SPOKENLOOM_PDFIUM_RC}"
        "#include <windows.h>\n"
        "#include \"${SPOKENLOOM_RESOURCE_HEADER_RC_PATH}\"\n\n"
        "IDR_SPOKENLOOM_PDFIUM RCDATA \"${SPOKENLOOM_PDFIUM_DLL_RC_PATH}\"\n"
        "IDR_SPOKENLOOM_PDFIUM_LICENSES RCDATA \"${SPOKENLOOM_PDFIUM_NOTICES_RC_PATH}\"\n")
endif()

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

# Build an independent Ogg Opus file reader for runtime verification only.
# These libraries are not linked into the Spokenloom application executable.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(INSTALL_CMAKE_PACKAGE_MODULE ON CACHE BOOL "" FORCE)

# Keep third-party dependency tests out of Spokenloom's test inventory.
set(SPOKENLOOM_PARENT_BUILD_TESTING "${BUILD_TESTING}")
set(BUILD_TESTING OFF)

FetchContent_Declare(
    ogg
    GIT_REPOSITORY https://github.com/xiph/ogg.git
    GIT_TAG 06a5e0262cdc28aa4ae6797627a783b5010440f0
)
FetchContent_MakeAvailable(ogg)

# Reuse the built Ogg and Opus targets instead of looking for installed
# package exports. The Ogg upstream build-tree config references an export
# file that is not produced by this FetchContent layout.
set(SPOKENLOOM_OPUSFILE_TEST_PACKAGE_DIR
    "${CMAKE_BINARY_DIR}/opusfile-test-packages")
file(MAKE_DIRECTORY "${SPOKENLOOM_OPUSFILE_TEST_PACKAGE_DIR}")
file(WRITE "${SPOKENLOOM_OPUSFILE_TEST_PACKAGE_DIR}/OggConfig.cmake"
    "if(NOT TARGET Ogg::ogg)\n"
    "    if(NOT TARGET ogg)\n"
    "        message(FATAL_ERROR \"The existing ogg build target is unavailable.\")\n"
    "    endif()\n"
    "    add_library(Ogg::ogg ALIAS ogg)\n"
    "endif()\n"
    "set(Ogg_FOUND TRUE)\n"
    "set(OGG_FOUND 1)\n")
set(Ogg_DIR "${SPOKENLOOM_OPUSFILE_TEST_PACKAGE_DIR}")
file(WRITE "${SPOKENLOOM_OPUSFILE_TEST_PACKAGE_DIR}/OpusConfig.cmake"
    "if(NOT TARGET Opus::opus)\n"
    "    message(FATAL_ERROR \"The existing Opus::opus build target is unavailable.\")\n"
    "endif()\n"
    "set(Opus_FOUND TRUE)\n"
    "set(OPUS_FOUND 1)\n")
set(Opus_DIR "${SPOKENLOOM_OPUSFILE_TEST_PACKAGE_DIR}")

# This probe reads local files only; HTTP, examples and documentation are
# unnecessary for the test-only decoder dependency.
set(OP_DISABLE_HTTP ON CACHE BOOL "" FORCE)
set(OP_DISABLE_EXAMPLES ON CACHE BOOL "" FORCE)
set(OP_DISABLE_DOCS ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    opusfile
    GIT_REPOSITORY https://github.com/xiph/opusfile.git
    GIT_TAG 6dfd29e7adb87f2e193575fc3fa88cbf1a0b27df
)

# This is a build-only test dependency. Do not generate upstream install or
# export rules that would try to package its existing Opus dependency.
set(SPOKENLOOM_PARENT_SKIP_INSTALL_RULES "${CMAKE_SKIP_INSTALL_RULES}")
set(CMAKE_SKIP_INSTALL_RULES ON)
FetchContent_MakeAvailable(opusfile)
set(CMAKE_SKIP_INSTALL_RULES "${SPOKENLOOM_PARENT_SKIP_INSTALL_RULES}")
unset(SPOKENLOOM_PARENT_SKIP_INSTALL_RULES)

set(BUILD_TESTING "${SPOKENLOOM_PARENT_BUILD_TESTING}")
unset(SPOKENLOOM_PARENT_BUILD_TESTING)

# Small, statically linked ZIP/XML readers for DOCX and EPUB source imports.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(INSTALL_PROJECT OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG 3.1.2
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(miniz)

set(PUGIXML_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PUGIXML_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    pugixml
    GIT_REPOSITORY https://github.com/zeux/pugixml.git
    GIT_TAG v1.16
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(pugixml)

add_executable(Spokenloom WIN32
    src/main.cpp
    src/app/OptionsDialog.cpp
    src/app/UserPreferences.cpp
    src/app/ThirdPartyNoticesDialog.cpp
    src/app/LiveRegionAnnouncer.cpp
    src/app/SpeechCredentialStore.cpp
    src/app/SpeechServiceDialog.cpp
    src/speech/SapiRateAdjustment.cpp
    src/speech/OpenAiCompatibleDiscovery.cpp
    src/speech/OpenAiCompatibleRequest.cpp
    src/speech/OpenAiCompatibleSpeechProvider.cpp
    src/speech/VoiceCatalog.cpp
    src/speech/Sapi5SpeechProvider.cpp
    src/speech/WindowsOneCoreSpeechProvider.cpp
    src/audio/Mp3Encoder.cpp
    src/audio/OggOpusEncoder.cpp
    src/audio/Sapi5ToMp3.cpp
    src/audio/Sapi5ToOpus.cpp
    src/documents/DocumentReader.cpp
    resources/Spokenloom.rc
)

if(SPOKENLOOM_ENABLE_PDFIUM)
    target_sources(Spokenloom PRIVATE "${SPOKENLOOM_PDFIUM_RC}")
    target_compile_definitions(Spokenloom PRIVATE SPOKENLOOM_ENABLE_PDFIUM=1)
endif()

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
    miniz
    pugixml::pugixml
    shell32
    advapi32
    oleacc
    uiautomationcore
    uuid
    winhttp
    ws2_32
    iphlpapi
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
# libopus, validate Ogg pages, and decode complete files through libopusfile.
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
target_link_libraries(SpokenloomOpusRuntimeProbe PRIVATE opus opusfile)
if(MSVC)
    target_compile_options(SpokenloomOpusRuntimeProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()

# Verify that Windows OneCore voices can synthesize real local audio.
# The probe skips only when the runner has no installed OneCore voices.
add_executable(SpokenloomOneCoreRuntimeProbe
    tests/OneCoreRuntimeProbe.cpp
    src/speech/VoiceCatalog.cpp
    src/speech/WindowsOneCoreSpeechProvider.cpp
)
target_include_directories(SpokenloomOneCoreRuntimeProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomOneCoreRuntimeProbe PRIVATE cxx_std_20)
target_compile_definitions(SpokenloomOneCoreRuntimeProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    SPOKENLOOM_ONECORE_RUNTIME_TRACE=1
)
target_link_libraries(SpokenloomOneCoreRuntimeProbe PRIVATE
    sapi
    ole32
    windowsapp
    mf
    mfplat
    mfreadwrite
    mfuuid
)
if(MSVC)
    target_compile_options(SpokenloomOneCoreRuntimeProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()

# Exercise the same local document importers used by the application.
add_executable(SpokenloomDocumentReaderRuntimeProbe
    tests/DocumentReaderRuntimeProbe.cpp
    src/documents/DocumentReader.cpp
)
target_include_directories(SpokenloomDocumentReaderRuntimeProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomDocumentReaderRuntimeProbe PRIVATE cxx_std_20)
target_compile_definitions(SpokenloomDocumentReaderRuntimeProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
target_link_libraries(SpokenloomDocumentReaderRuntimeProbe PRIVATE
    miniz
    pugixml::pugixml
    ole32
)
if(SPOKENLOOM_ENABLE_PDFIUM)
    target_sources(SpokenloomDocumentReaderRuntimeProbe PRIVATE "${SPOKENLOOM_PDFIUM_RC}")
    target_compile_definitions(SpokenloomDocumentReaderRuntimeProbe PRIVATE SPOKENLOOM_ENABLE_PDFIUM=1)
endif()

if(MSVC)
    target_compile_options(SpokenloomDocumentReaderRuntimeProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()

if(SPOKENLOOM_ENABLE_LONG_STRESS_TESTS)
# Stress malformed, truncated and mutated ZIP/XML document inputs with a
# deterministic seed. This target deliberately omits PDFium.
add_executable(SpokenloomDocumentReaderMutationProbe
    tests/DocumentReaderMutationProbe.cpp
    src/documents/DocumentReader.cpp
)
target_include_directories(SpokenloomDocumentReaderMutationProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomDocumentReaderMutationProbe PRIVATE cxx_std_20)
target_compile_definitions(SpokenloomDocumentReaderMutationProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
target_link_libraries(SpokenloomDocumentReaderMutationProbe PRIVATE
    miniz
    pugixml::pugixml
    ole32
)
if(MSVC)
    target_compile_options(SpokenloomDocumentReaderMutationProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()
endif()

# Verify the OpenAI-compatible request contract without requiring a live provider.
add_executable(SpokenloomOpenAiCompatibleRuntimeProbe
    tests/OpenAiCompatibleRuntimeProbe.cpp
    src/speech/OpenAiCompatibleDiscovery.cpp
    src/speech/OpenAiCompatibleRequest.cpp
    src/speech/OpenAiCompatibleSpeechProvider.cpp
    src/speech/Sapi5SpeechProvider.cpp
    src/speech/SapiRateAdjustment.cpp
    src/audio/Sapi5ToMp3.cpp
    src/audio/Sapi5ToOpus.cpp
    src/audio/Mp3Encoder.cpp
    src/audio/OggOpusEncoder.cpp
)
target_include_directories(SpokenloomOpenAiCompatibleRuntimeProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomOpenAiCompatibleRuntimeProbe PRIVATE cxx_std_20)
target_compile_definitions(SpokenloomOpenAiCompatibleRuntimeProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
target_link_libraries(SpokenloomOpenAiCompatibleRuntimeProbe PRIVATE
    winhttp
    mf
    mfplat
    mfreadwrite
    mfuuid
    ole32
    sapi
    windowsapp
    ws2_32
    iphlpapi
    opus
)
if(MSVC)
    target_compile_options(SpokenloomOpenAiCompatibleRuntimeProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()

# Verify that a selected SAPI rate is read back from a real voice before
# speech is generated into an in-memory stream.
add_executable(SpokenloomSapiRateRuntimeProbe
    tests/SapiRateRuntimeProbe.cpp
    src/speech/SapiRateAdjustment.cpp
)
target_include_directories(SpokenloomSapiRateRuntimeProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomSapiRateRuntimeProbe PRIVATE cxx_std_20)
target_link_libraries(SpokenloomSapiRateRuntimeProbe PRIVATE sapi ole32)
if(MSVC)
    target_compile_options(SpokenloomSapiRateRuntimeProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()

# Verify that status updates expose a polite live region and raise WinEvents.
add_executable(SpokenloomAccessibilityRuntimeProbe
    tests/AccessibilityRuntimeProbe.cpp
    src/app/LiveRegionAnnouncer.cpp
    resources/Spokenloom.rc
)
target_include_directories(SpokenloomAccessibilityRuntimeProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomAccessibilityRuntimeProbe PRIVATE cxx_std_20)
target_compile_definitions(SpokenloomAccessibilityRuntimeProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
target_link_libraries(SpokenloomAccessibilityRuntimeProbe PRIVATE
    ole32
    oleacc
    uiautomationcore
    uuid
    comctl32
)
if(MSVC)
    target_compile_options(SpokenloomAccessibilityRuntimeProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()

# Verify that speech API keys are stored separately in Windows Credential Manager.
add_executable(SpokenloomCredentialRuntimeProbe
    tests/CredentialRuntimeProbe.cpp
    src/app/SpeechCredentialStore.cpp
    src/speech/OpenAiCompatibleRequest.cpp
)
target_include_directories(SpokenloomCredentialRuntimeProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomCredentialRuntimeProbe PRIVATE cxx_std_20)
target_compile_definitions(SpokenloomCredentialRuntimeProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
target_link_libraries(SpokenloomCredentialRuntimeProbe PRIVATE
    advapi32
    winhttp
    ws2_32
)
if(MSVC)
    target_compile_options(SpokenloomCredentialRuntimeProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()

# Verify that all persistent user settings survive a registry round-trip.
add_executable(SpokenloomPreferencesRuntimeProbe
    tests/PreferencesRuntimeProbe.cpp
    src/app/UserPreferences.cpp
)
target_include_directories(SpokenloomPreferencesRuntimeProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomPreferencesRuntimeProbe PRIVATE cxx_std_20)
target_compile_definitions(SpokenloomPreferencesRuntimeProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
target_link_libraries(SpokenloomPreferencesRuntimeProbe PRIVATE advapi32)
if(MSVC)
    target_compile_options(SpokenloomPreferencesRuntimeProbe PRIVATE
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


if(SPOKENLOOM_ENABLE_LONG_STRESS_TESTS)
# Exercise both production encoders with long synthetic streams, irregular
# PCM blocks, bounded-memory checks, and abort cleanup. This target only
# creates temporary compressed outputs; it never writes an intermediate WAV.
add_executable(SpokenloomAudioStreamingSoakProbe
    tests/AudioStreamingSoakProbe.cpp
    src/audio/Mp3Encoder.cpp
    src/audio/OggOpusEncoder.cpp
)
target_include_directories(SpokenloomAudioStreamingSoakProbe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(SpokenloomAudioStreamingSoakProbe PRIVATE cxx_std_20)
target_compile_definitions(SpokenloomAudioStreamingSoakProbe PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
target_link_libraries(SpokenloomAudioStreamingSoakProbe PRIVATE
    mf
    mfplat
    mfreadwrite
    mfuuid
    ole32
    opus
    psapi
)
if(MSVC)
    target_compile_options(SpokenloomAudioStreamingSoakProbe PRIVATE
        /W4 /permissive- /utf-8 /EHsc
    )
endif()
endif()

# CTest gives local runs and CI one consistent test inventory. The probes
# create temporary inputs/outputs and remove them when they finish.
if(BUILD_TESTING)
    add_test(NAME Mp3Runtime
        COMMAND $<TARGET_FILE:SpokenloomMp3RuntimeProbe>)
    add_test(NAME OpusRuntime
        COMMAND $<TARGET_FILE:SpokenloomOpusRuntimeProbe>)
    add_test(NAME OneCoreRuntime
        COMMAND $<TARGET_FILE:SpokenloomOneCoreRuntimeProbe>)
    add_test(NAME DocumentReaderRuntime
        COMMAND $<TARGET_FILE:SpokenloomDocumentReaderRuntimeProbe>)
    add_test(NAME PreferencesRuntime
        COMMAND $<TARGET_FILE:SpokenloomPreferencesRuntimeProbe>)
    add_test(NAME SapiRateRuntime
        COMMAND $<TARGET_FILE:SpokenloomSapiRateRuntimeProbe>)
    add_test(NAME AccessibilityRuntime
        COMMAND $<TARGET_FILE:SpokenloomAccessibilityRuntimeProbe>)
    add_test(NAME CredentialRuntime
        COMMAND $<TARGET_FILE:SpokenloomCredentialRuntimeProbe>)
    add_test(NAME OpenAiCompatibleRuntime
        COMMAND $<TARGET_FILE:SpokenloomOpenAiCompatibleRuntimeProbe>)

    set_tests_properties(
        Mp3Runtime
        OpusRuntime
        OneCoreRuntime
        DocumentReaderRuntime
        PreferencesRuntime
        SapiRateRuntime
        AccessibilityRuntime
        CredentialRuntime
        OpenAiCompatibleRuntime
        PROPERTIES TIMEOUT 120 LABELS "runtime"
    )
endif()

if(BUILD_TESTING AND SPOKENLOOM_ENABLE_LONG_STRESS_TESTS)
    add_test(NAME DocumentReaderMutation
        COMMAND $<TARGET_FILE:SpokenloomDocumentReaderMutationProbe>)
    add_test(NAME AudioStreamingSoak
        COMMAND $<TARGET_FILE:SpokenloomAudioStreamingSoakProbe>)

    set_tests_properties(
        DocumentReaderMutation
        PROPERTIES TIMEOUT 180 LABELS "runtime;stress;mutation"
    )
    set_tests_properties(
        AudioStreamingSoak
        PROPERTIES TIMEOUT 2700 LABELS "runtime;stress;soak"
    )
endif()
