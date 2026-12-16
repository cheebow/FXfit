cmake_minimum_required(VERSION 3.25)   # 3.25: CheebowAudioKit

# Must come before project(): after it, CMake has already fixed the target to the macOS version of the build machine.
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")

project(FXfit VERSION 0.1.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Build options (the shared library's names, so that its plug-in function and its build checks read the same values)
# ---------------------------------------------------------------------------
#   CHEEBOW_COPY_PLUGIN         copy the built plug-ins into ~/Library/Audio/Plug-Ins. OFF unless asked for; only the
#                               Dev identity can be copied; refused in distribution builds, on CI and with
#                               -DCHEEBOW_FORBID_PLUGIN_COPY=ON (verification builds)
#   CHEEBOW_DEV_IDENTITY        ON: build "FXfit Dev" (Fxfd, info.cheebow.fxfit.dev), next to an installed release
#   CHEEBOW_DISTRIBUTION_BUILD  the release build (release identity, pinned dependencies only, no copy)
option(CHEEBOW_COPY_PLUGIN "Development builds only: copy the built plug-ins into ~/Library/Audio/Plug-Ins" OFF)
option(CHEEBOW_DEV_IDENTITY "Build the separate 'FXfit Dev' identity" ON)
option(CHEEBOW_DISTRIBUTION_BUILD "Distribution build: release identity, pinned dependencies only, no copy" OFF)
option(FXFIT_BUILD_TESTS "Build the tests" ON)

# ---------------------------------------------------------------------------
# CheebowAudioKit (docs/DEVELOPMENT.md, "The shared library")
# ---------------------------------------------------------------------------
# The product uses the CHEEBOW shared library: the standard plug-in build (cheebow_add_plugin), parameters and state,
# the common UI, test helpers and the build checks. It is developed in the maintainer's private repository
# CheebowAudioKit; what published products use is exported to the public CheebowAudioKit-Shared (one commit there =
# the export of one commit of the development repository, recorded in its SDK-MANIFEST.json). FXfit pins one full
# commit of it:
#   FXFIT_KIT_SDK_COMMIT     the commit of CheebowAudioKit-Shared
#   FXFIT_KIT_SOURCE_COMMIT  the commit of the development repository it was exported from (another repository, another SHA)
# The URL can be changed (for example a local copy of the repository); the pinned commit alone decides the content.
#
# Development together with the shared library: -DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=<a local CheebowAudioKit>
# uses that folder instead (the configuration says so). A distribution build (scripts/package.sh) refuses it and
# builds from the pinned commit only.
set(FXFIT_KIT_SDK_VERSION "0.16.0")
set(FXFIT_KIT_SDK_COMMIT "667512fd147e305b0d074db7545b1eabd1b464f6")
set(FXFIT_KIT_SOURCE_COMMIT "5944c3ae666913f7c93c270e14916b7395072408")
set(FXFIT_KIT_SDK_REPOSITORY "https://github.com/cheebow/CheebowAudioKit-Shared.git" CACHE STRING
    "Git URL of CheebowAudioKit-Shared (the pinned commit decides the content)")

# Before the shared library is fetched (so these cannot come from it): a distribution build does not use a local
# CheebowAudioKit (also not one left in the cache) and does not skip the fetch of the pinned commit.
set(_fxfit_kit_override "")
if(DEFINED FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT AND NOT "${FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT}" STREQUAL "")
    set(_fxfit_kit_override "${FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT}")
endif()
if(CHEEBOW_DISTRIBUTION_BUILD)
    if(NOT _fxfit_kit_override STREQUAL "")
        message(FATAL_ERROR "A distribution build does not accept the local CheebowAudioKit FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT="
                            "\"${_fxfit_kit_override}\" (possibly left in the CMake cache): it builds from the pinned commit only. "
                            "Use a new build folder without it.")
    endif()
    foreach(_disconnected FETCHCONTENT_FULLY_DISCONNECTED FETCHCONTENT_UPDATES_DISCONNECTED FETCHCONTENT_UPDATES_DISCONNECTED_CHEEBOWAUDIOKIT)
        if(${_disconnected})
            message(FATAL_ERROR "A distribution build does not accept ${_disconnected}=ON: the shared library must be fetched at the pinned commit")
        endif()
    endforeach()
endif()

include(FetchContent)
FetchContent_Declare(CheebowAudioKit GIT_REPOSITORY "${FXFIT_KIT_SDK_REPOSITORY}" GIT_TAG "${FXFIT_KIT_SDK_COMMIT}" SOURCE_SUBDIR cmake)
FetchContent_MakeAvailable(CheebowAudioKit)   # fetched (or the local one), not added yet: SOURCE_SUBDIR has no CMakeLists.txt
if(CHEEBOW_DISTRIBUTION_BUILD)
    # Before any code of the fetched tree runs: it is the pinned commit, with nothing changed or added.
    find_package(Git REQUIRED)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${cheebowaudiokit_SOURCE_DIR}" rev-parse HEAD
                    OUTPUT_VARIABLE _kit_head OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${cheebowaudiokit_SOURCE_DIR}" status --porcelain --untracked-files=all
                    OUTPUT_VARIABLE _kit_status OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT _kit_head STREQUAL FXFIT_KIT_SDK_COMMIT OR NOT _kit_status STREQUAL "")
        message(FATAL_ERROR "The shared library in ${cheebowaudiokit_SOURCE_DIR} is not the pinned commit ${FXFIT_KIT_SDK_COMMIT}: "
                            "it is at \"${_kit_head}\", changed or added files: \"${_kit_status}\"")
    endif()
endif()
if(NOT EXISTS "${cheebowaudiokit_SOURCE_DIR}/cmake/CheebowProductBuild.cmake")
    message(FATAL_ERROR "${cheebowaudiokit_SOURCE_DIR} has no cmake/CheebowProductBuild.cmake")
endif()
include("${cheebowaudiokit_SOURCE_DIR}/cmake/CheebowProductBuild.cmake")
# The series' build checks: the auto-copy (exactly ON or OFF, never one string with several -D, only the Dev identity,
# never in distribution builds, on CI or with CHEEBOW_FORBID_PLUGIN_COPY=ON), and which shared library is used.
cheebow_product_check_copy(PREFIX FXFIT COPY_VARIABLE CHEEBOW_COPY_PLUGIN DEV_VARIABLE CHEEBOW_DEV_IDENTITY
                           DISTRIBUTION_VARIABLE CHEEBOW_DISTRIBUTION_BUILD)
# SOURCE_PATHS: a distribution build stops when these folders hold files that Git ignores (and when the work tree has
# changed or untracked files): it is built from the files of one commit only.
cheebow_product_verify_shared(PREFIX FXFIT DISTRIBUTION_VARIABLE CHEEBOW_DISTRIBUTION_BUILD SOURCE_PATHS src tests)

# JUCE: pinned to a full commit, the same one as CheebowAudioKit (9.0.6). The archive is checked against its
# SHA-256; a local JUCE (-DFETCHCONTENT_SOURCE_DIR_JUCE=<checkout>, to avoid the download) must be that commit too.
# JUCE's own sources are not changed. To update: docs/DEVELOPMENT.md, "Dependencies".
set(FXFIT_JUCE_VERSION "9.0.6")
set(FXFIT_JUCE_COMMIT "654bdbc7a9db0dae90849b44abe91f339e9f0768")
set(FXFIT_JUCE_ARCHIVE_SHA256 "152ac7a137bf738454ee49309ae969d0ae3abdeef7ebf1fb0c479c1f9ccc39b9")
set(FXFIT_JUCE_TREE_SHA256 "2a6559e25b08315e07b6740c33613bc31edd4c864f2c5b05fa5113c5803b299b")
cheebow_product_fetch_dependency(NAME JUCE REPOSITORY https://github.com/juce-framework/JUCE VERSION "${FXFIT_JUCE_VERSION}"
    COMMIT "${FXFIT_JUCE_COMMIT}" SHA256 "${FXFIT_JUCE_ARCHIVE_SHA256}"
    TREE_SHA256 "${FXFIT_JUCE_TREE_SHA256}" TREE_PATHS modules extras/Build)

# Rubber Band (GPL-2.0-or-later; FXfit is AGPL-3.0, so it may be combined) does the pitch-preserving time stretch of
# Mode Stretch (docs/DECISIONS.md D-005). The same pin as FXtend: the full commit that the tag v4.0.0 points at, with the
# archive's SHA-256 and the content hash of every file. Only its single-file build is used.
# A local copy of that commit can be given with -DFETCHCONTENT_SOURCE_DIR_RUBBERBAND=<folder> (checked against the hash).
cheebow_product_fetch_dependency(NAME rubberband REPOSITORY https://github.com/breakfastquay/rubberband
    COMMIT 1d95888bec3ae0a17c0c4af791810d5a63f6bc35
    SHA256 0d6fe8fcc54d8e0b7da1a67ebdb0129dd62f983ecbfb66650c65f977d46fe20f
    TREE_SHA256 a20c45a988c79a663104cd3fb911a10071822f59348500005700e63f56ad2382)
add_library(rubberband STATIC ${rubberband_SOURCE_DIR}/single/RubberBandSingle.cpp)
target_include_directories(rubberband SYSTEM PUBLIC ${rubberband_SOURCE_DIR})
target_compile_options(rubberband PRIVATE -w)
set_target_properties(rubberband PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER "Dependencies")
# Linked statically, its symbols hidden: another plug-in in the same host with its own Rubber Band cannot clash with it.
cheebow_hide_symbols(rubberband)
if(APPLE)
    target_link_libraries(rubberband PUBLIC "-framework Accelerate")
endif()

# The shared library itself, built with this product's JUCE, inside this build folder.
set(CHEEBOW_KIT_WITH_JUCE ON CACHE BOOL "FXfit uses the JUCE parts of the shared library" FORCE)
# The standard plug-in build of the series (cheebow_add_plugin, CheebowAudioKit::juce_plugin, the test helpers): an
# option of CheebowAudioKit-Shared since 0.16.0 (the development repository always provides them).
set(CHEEBOW_KIT_WITH_PLUGIN_BUILD ON CACHE BOOL "FXfit uses the standard plug-in build of the shared library" FORCE)
add_subdirectory("${cheebowaudiokit_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_deps/cheebowaudiokit-build" EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# The plug-in. Identifiers come from plugin.json (written once by the generator): never change them after a
# release (AGENTS.md, "Identifiers"). cheebow_add_plugin checks them against the series' ID registry.
# ---------------------------------------------------------------------------
set(FXFIT_SOURCES
    src/engine/Detection.cpp
    src/engine/Detection.h
    src/engine/Interpolation.h
    src/engine/PlaybackEngine.cpp
    src/engine/PlaybackEngine.h
    src/engine/SampleData.h
    src/engine/SampleHandoff.cpp
    src/engine/SampleHandoff.h
    src/engine/TransportClock.cpp
    src/engine/TransportClock.h
    src/plugin/Parameters.cpp
    src/plugin/Parameters.h
    src/plugin/PluginProcessor.cpp
    src/plugin/PluginProcessor.h
    src/plugin/SampleLoader.cpp
    src/plugin/StretchRenderer.cpp
    src/plugin/StretchRenderer.h
    src/plugin/SampleLoader.h
    src/plugin/StateContainer.cpp
    src/plugin/StateContainer.h
    src/ui/Logo.cpp
    src/ui/Logo.h
    src/ui/TimelineView.cpp
    src/ui/TimelineView.h
    src/ui/WaveformView.cpp
    src/ui/WaveformView.h
    src/ui/PluginEditor.cpp
    src/ui/PluginEditor.h)

cheebow_add_plugin(FXfit
    PRODUCT_NAME "FXfit"
    VERSION ${PROJECT_VERSION}
    COMPANY_NAME "CHEEBOW"
    BUNDLE_ID info.cheebow.fxfit
    MANUFACTURER_CODE Chbw
    PLUGIN_CODE Fxft
    DEV_PLUGIN_CODE Fxfd
    TYPE instrument
    FORMATS AU VST3 Standalone
    SOURCES ${FXFIT_SOURCES}
    LINK_LIBRARIES CheebowAudioKit::juce_ui CheebowAudioKit::juce_plugin juce::juce_cryptography rubberband
    JUCE_ARGS ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/branding/icon-1024.png")
# The icon: tools/branding/make_assets.py writes assets/branding/icon.svg, scripts/make_icons.sh makes the PNG (docs/BRANDING.md).
# FXfit has no preset feature of its own (docs/DECISIONS.md): it uses the parameters, the state and ApplyScope of
# juce_plugin, and no preset part of the shared library. juce_cryptography: the SHA-256 of the sample embedded in the
# DAW state (JUCE's own module, no new dependency).
target_include_directories(FXfit PRIVATE src)
# Audio file formats: FXfit reads WAV and AIFF only (src/plugin/SampleLoader.cpp names the two formats). The other
# codecs that JUCE's juce_audio_formats would compile in (FLAC, Ogg Vorbis, Opus: third-party code inside JUCE) are
# switched off, so that they are not part of the plug-in at all.
target_compile_definitions(FXfit PUBLIC JUCE_USE_FLAC=0 JUCE_USE_OGGVORBIS=0 JUCE_USE_OPUS=0)
# The version, the kind of build (Release / Trial / Dev) and the commit for the About screen (CheebowBuildInfo.h). The
# version is project(VERSION); the kind is -DCHEEBOW_BUILD_KIND (empty: Release for a distribution build, Dev otherwise;
# only a distribution build may call itself Release; a trial is Trial).
cheebow_product_build_info(TARGET FXfit DISTRIBUTION_VARIABLE CHEEBOW_DISTRIBUTION_BUILD)
cheebow_product_verify_copy_targets(FXfit COPY_VARIABLE CHEEBOW_COPY_PLUGIN)

if(FXFIT_BUILD_TESTS)
    enable_testing()
    cheebow_add_plugin_tests(fxfit_tests PLUGIN FXfit SOURCES tests/ProductTests.cpp tests/P2Tests.cpp tests/P3Tests.cpp tests/P4Tests.cpp tests/StateCompatTests.cpp tests/SampleLevelTests.cpp tests/TestSupport.h)
    target_compile_definitions(fxfit_tests PRIVATE
        FXFIT_EXPECTED_PARAMS="${CMAKE_CURRENT_SOURCE_DIR}/tests/expected_parameters.txt"
        FXFIT_PLUGINLAB_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/pluginlab/fixtures")
endif()
