cmake_minimum_required(VERSION 3.22)

# Statische MSVC-Runtime: das Plugin braucht kein extra VC++-Redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Versionsnummer kommt aus der Datei VERSION (wird beim Release hochgezählt)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" APP_VERSION LIMIT_COUNT 1)
string(STRIP "${APP_VERSION}" APP_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(PbReverb3D VERSION ${APP_VERSION})

add_subdirectory(libs/JUCE)
include(design/DesignSystem.cmake)
include(kit/PbKit.cmake)

pb_add_plugin(PbReverb3D
    NAME        "FH Reverb 4D"
    CODE        Rv3D
    PRO
    CATEGORIES  Fx Reverb
    SOURCES     Source/Scene.cpp Source/Reverb3DDsp.cpp Source/RoomLink.cpp Source/RoomModels.cpp Source/RoomView.cpp Source/Plugin.cpp
    DSP_SOURCES Source/Scene.cpp Source/Reverb3DDsp.cpp Source/RoomLink.cpp
    STRINGS     Source/Strings.cpp
    TEST        Tests/Reverb3DTest.cpp)

design_system_add_test()

# Werkzeuge (nicht Teil des Plugins), gegen den Code des Plugins gelinkt:
#   PbReverb3DScenes     rendert den Editor für jede Raumart in ein PNG (Draufsicht und 3D)
#   PbReverb3DSyncCheck  prüft das Zusammenspiel echter Instanzen (Sync-Gruppe, Parameter, Speichern/Laden)
foreach(tool Scenes SyncCheck)
    add_executable(PbReverb3D${tool} Tools/${tool}.cpp)
    target_link_libraries(PbReverb3D${tool} PRIVATE PbReverb3D)
    target_compile_definitions(PbReverb3D${tool} PRIVATE $<TARGET_PROPERTY:PbReverb3D,COMPILE_DEFINITIONS>)
    target_include_directories(PbReverb3D${tool} PRIVATE $<TARGET_PROPERTY:PbReverb3D,INCLUDE_DIRECTORIES>)
    target_compile_features(PbReverb3D${tool} PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(PbReverb3D${tool} PRIVATE /utf-8)
    endif()
endforeach()
