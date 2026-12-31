cmake_minimum_required(VERSION 3.22)

project(DIG VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "Mindest-macOS-Version")
# Vorerst nur Apple Silicon (schneller zu bauen).
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")

# Bibliotheken: liegen lokal in libs/ (nicht im Repository). Fehlen sie (z. B. im CI), holt CMake genau diese Versionen.
include(FetchContent)
if(EXISTS "${CMAKE_SOURCE_DIR}/libs/JUCE/CMakeLists.txt")
    add_subdirectory(libs/JUCE)
else()
    FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 9.0.7 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(juce)
endif()
set(DIG_STRETCH_DIR "${CMAKE_SOURCE_DIR}/libs/signalsmith-stretch-1.4.0")
set(DIG_LINEAR_DIR "${CMAKE_SOURCE_DIR}/libs/signalsmith-linear-0.6.4")
if(NOT EXISTS "${DIG_STRETCH_DIR}/signalsmith-stretch.h")
    # nur Header: SOURCE_SUBDIR ins Leere = herunterladen, aber nichts davon mitbauen
    FetchContent_Declare(signalsmith_stretch GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
                         GIT_TAG 1.4.0 GIT_SHALLOW TRUE SOURCE_SUBDIR dig-header-only)
    FetchContent_Declare(signalsmith_linear GIT_REPOSITORY https://github.com/Signalsmith-Audio/linear.git
                         GIT_TAG 0.6.4 GIT_SHALLOW TRUE SOURCE_SUBDIR dig-header-only)
    FetchContent_MakeAvailable(signalsmith_stretch signalsmith_linear)
    set(DIG_STRETCH_DIR "${signalsmith_stretch_SOURCE_DIR}")
    set(DIG_LINEAR_DIR "${signalsmith_linear_SOURCE_DIR}")
endif()

# ---------------------------------------------------------------------------
# Build-Stempel (Nummer + Zeit). Tools/build.sh schreibt ihn vor jedem Build neu.
# ---------------------------------------------------------------------------
set(DIG_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
if(NOT EXISTS "${DIG_GENERATED_DIR}/BuildStamp.h")
    file(WRITE "${DIG_GENERATED_DIR}/BuildStamp.h"
        "#pragma once\n#define DIG_BUILD_NUMBER 0\n#define DIG_BUILD_TIME \"unknown\"\n")
endif()

# ---------------------------------------------------------------------------
# Quellen. Kern + Plugin werden in Plugin UND Test-Programm kompiliert
# (bewusst keine statische Lib: JUCE-Module würden sonst doppelt gelinkt).
# ---------------------------------------------------------------------------
set(DIG_CORE_SOURCES
    Source/Core/BuildInfo.cpp
    Source/Core/SamplePlayer.cpp
    Source/Core/RecordLoader.cpp
    Source/Core/PeakMap.cpp
    Source/Core/TempoAnalyzer.cpp
    Source/Core/ChopPicker.cpp
    Source/Core/KeyAnalyzer.cpp
    Source/Core/DrumShare.cpp
    Source/Core/StemSpectrum.cpp
    Source/Core/Resampler.cpp
    Source/Core/StemSeparator.cpp
    Source/Core/StemCache.cpp
    Source/Core/ChopRender.cpp
    Source/Core/DrumTranscriber.cpp
    Source/Core/PitchTranscriber.cpp
    Source/Core/Crate.cpp
    Source/Core/Take.cpp
    Source/Core/PixelFont.cpp
    Source/Core/Discogs.cpp
    Source/Core/RecordFetcher.cpp
    Source/Core/CatalogCounter.cpp
    Source/Core/RecordHistory.cpp
    Source/Core/DigSession.cpp
    Source/Core/RecordInfo.cpp
    Source/Core/DigFilter.cpp
    Source/Core/OnnxStemModel.cpp
    Source/Core/Setup.cpp
    Source/Core/Loudness.cpp
    Source/Core/Installer.cpp)

set(DIG_PLUGIN_SOURCES
    Source/Plugin/AppSettings.cpp
    Source/Plugin/PluginProcessor.cpp
    Source/Plugin/Exporter.cpp
    Source/Plugin/PluginEditor.cpp
    Source/Plugin/PluginEditorRefresh.cpp
    Source/Plugin/PluginEditorPaint.cpp
    Source/Plugin/Ui/DigLookAndFeel.cpp
    Source/Plugin/Ui/Drawing.cpp
    Source/Plugin/Ui/EditorLayout.cpp
    Source/Plugin/Ui/EditorTexts.cpp
    Source/Plugin/Ui/Controls.cpp
    Source/Plugin/Ui/TempoControls.cpp
    Source/Plugin/Ui/OverviewWaveform.cpp
    Source/Plugin/Ui/PadButton.cpp
    Source/Plugin/Ui/ExportGrip.cpp
    Source/Plugin/Ui/SeqView.cpp
    Source/Plugin/Ui/StemMixer.cpp
    Source/Plugin/Ui/SamplesHint.cpp
    Source/Plugin/Ui/FilterSheet.cpp
    Source/Plugin/Ui/SetupSheet.cpp)

# Time-Stretch (Schritt 3.3+): Signalsmith Stretch 1.4.0 + Signalsmith Linear 0.6.4 (beide MIT, nur Header).
# SYSTEM: Warnungen aus fremdem Code nicht anzeigen (unsere strengen Warnungen gelten nur für eigenen Code).
add_library(dig_stretch INTERFACE)
target_include_directories(dig_stretch SYSTEM INTERFACE
    "${DIG_STRETCH_DIR}"
    "${DIG_LINEAR_DIR}/include")
if(APPLE)
    target_compile_definitions(dig_stretch INTERFACE SIGNALSMITH_USE_ACCELERATE=1)   # schnelle FFT von macOS
    target_link_libraries(dig_stretch INTERFACE "-framework Accelerate")
endif()

# Stem-Trennung: ONNX Runtime 1.32 (MIT). Gebraucht werden zum Bauen nur die Header – die Bibliothek lädt
# das Plugin zur Laufzeit selbst (dlopen / LoadLibrary), sie wird also nicht gelinkt.
# Mac: Tools/stem-deps.sh legt alles bereit. Windows: CMake holt das offizielle Archiv (die DLL darin kommt in den Installer).
set(DIG_DEPS_DIR "$ENV{HOME}/Library/Developer/DIG-Deps" CACHE PATH "Abhängigkeiten außerhalb von iCloud")
set(DIG_ORT_INCLUDE "${DIG_DEPS_DIR}/onnxruntime-osx-arm64-1.32.0/include")
add_library(dig_onnx INTERFACE)
if(APPLE)
    if(NOT EXISTS "${DIG_ORT_INCLUDE}/onnxruntime_cxx_api.h")
        message(FATAL_ERROR "ONNX Runtime fehlt – bitte zuerst ./Tools/stem-deps.sh ausführen")
    endif()
    target_include_directories(dig_onnx SYSTEM INTERFACE "${DIG_ORT_INCLUDE}")
    target_compile_definitions(dig_onnx INTERFACE DIG_HAS_ONNX=1)
elseif(WIN32)
    FetchContent_Declare(onnxruntime
        URL https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-win-x64-1.32.0.zip
        URL_HASH SHA256=aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127
        SOURCE_SUBDIR dig-header-only)
    FetchContent_MakeAvailable(onnxruntime)
    target_include_directories(dig_onnx SYSTEM INTERFACE "${onnxruntime_SOURCE_DIR}/include")
    target_compile_definitions(dig_onnx INTERFACE DIG_HAS_ONNX=1)
elseif(DIG_LINUX_ORT_DIR)
    # nur zum Testen: Ordner des entpackten onnxruntime-linux-x64-Archivs
    target_include_directories(dig_onnx SYSTEM INTERFACE "${DIG_LINUX_ORT_DIR}/include")
    target_compile_definitions(dig_onnx INTERFACE DIG_HAS_ONNX=1)
else()
    # Linux (nur CI): ohne Stem-Engine, das Mischpult bleibt aus
    target_compile_definitions(dig_onnx INTERFACE DIG_HAS_ONNX=0)
endif()

# Visual Studio: Quelltext ist UTF-8 (Umlaute, Pfeile, ·), große Dateien
if(MSVC)
    add_compile_options(/utf-8 /bigobj)
endif()
if(APPLE)
    set(DIG_FORMATS AU VST3 Standalone)
else()
    set(DIG_FORMATS VST3 Standalone)
endif()

set(DIG_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    DIG_VERSION_STRING="${PROJECT_VERSION}")

# U1: freie Schriften (SIL OFL 1.1) eingebettet – gleicher Look auf Mac, Windows und in den Snapshots
juce_add_binary_data(dig_fonts
    NAMESPACE DigFonts
    HEADER_NAME DigFonts.h
    SOURCES
        Resources/Fonts/Barlow-Bold.ttf
        Resources/Fonts/NunitoSans-SemiBold.ttf
        Resources/Fonts/NunitoSans-Regular.ttf)
set_target_properties(dig_fonts PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------------------
# Das Plugin: VST3 + AU + Standalone, Instrument mit MIDI-Eingang
# ---------------------------------------------------------------------------
juce_add_plugin(DIG
    COMPANY_NAME "Crate Cat"
    BUNDLE_ID "com.cratecat.cratecat"
    PLUGIN_MANUFACTURER_CODE DgLb
    PLUGIN_CODE Dig1
    FORMATS ${DIG_FORMATS}
    PRODUCT_NAME "Crate Cat"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    VST3_CATEGORIES Instrument Sampler
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

juce_generate_juce_header(DIG)
target_sources(DIG PRIVATE ${DIG_CORE_SOURCES} ${DIG_PLUGIN_SOURCES})
target_include_directories(DIG PRIVATE Source "${DIG_GENERATED_DIR}")
target_compile_definitions(DIG PUBLIC ${DIG_DEFINITIONS})
target_link_libraries(DIG
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_cryptography
        dig_stretch
        dig_onnx
        dig_fonts
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Test-Programm: Unit-Tests + UI-Snapshots (DigTests --snapshot <ordner>)
# ---------------------------------------------------------------------------
juce_add_console_app(DigTests PRODUCT_NAME "DigTests")
juce_generate_juce_header(DigTests)

target_sources(DigTests PRIVATE
    ${DIG_CORE_SOURCES}
    ${DIG_PLUGIN_SOURCES}
    Tests/TestMain.cpp
    Tests/CoreTests.cpp
    Tests/ProcessorTests.cpp
    Tests/AnalysisTests.cpp
    Tests/StretchTests.cpp
    Tests/StemTests.cpp
    Tests/ExportTests.cpp
    Tests/WorkflowTests.cpp
    Tests/DiscogsTests.cpp
    Tests/FetchTests.cpp
    Tests/HistoryTests.cpp
    Tests/FilterTests.cpp
    Tests/UiTests.cpp
    Tests/SetupTests.cpp
    Tests/LoudnessTests.cpp
    Tests/InstallerTests.cpp)
target_include_directories(DigTests PRIVATE Tests)
target_include_directories(DigTests PRIVATE Source "${DIG_GENERATED_DIR}")
target_compile_definitions(DigTests PRIVATE ${DIG_DEFINITIONS} DIG_TESTS=1
    DIG_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Tests/fixtures")   # eingefrorene Zustände
target_link_libraries(DigTests
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_cryptography
        dig_stretch
        dig_onnx
        dig_fonts
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# Unter Windows Debug-Infos im Test-Programm (Aufrufstapel bei Abstürzen im CI). 16 MB Stack: Die Tests legen
# viele Prozessoren auf den Stack, MSVC gibt jedem eigenen Platz – mit den üblichen 1 MB lief ProcessorTests über
# (Mac: 8 MB). Das Plugin betrifft das nicht, dort legt die DAW den Prozessor im Heap an.
if(MSVC)
    target_compile_options(DigTests PRIVATE /Z7)
    target_link_options(DigTests PRIVATE /DEBUG /STACK:16777216)
endif()
