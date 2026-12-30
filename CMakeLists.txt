cmake_minimum_required(VERSION 3.22)
if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
endif()
project(FLPluginWrapper VERSION 2.2.0 LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJC OBJCXX)
    set(FORMATS AU)
else()
    set(FORMATS VST3) # nur zum Testen
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(juce
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.15
    GIT_SHALLOW ON)
FetchContent_MakeAvailable(juce)

# JUCE nur einmal uebersetzen und in alle Plugins einbinden. Sonst wuerde jedes Plugin seine eigene Kopie bauen.
# JUCE gibt die Quelltexte seiner Module an jedes Ziel weiter, deshalb wandern sie hier in eine gemeinsame Bibliothek.
set(MODULES juce_audio_basics juce_audio_devices juce_audio_formats juce_audio_processors juce_audio_processors_headless
            juce_audio_utils juce_core juce_data_structures juce_events juce_graphics juce_gui_basics juce_gui_extra)
add_library(fpw_juce STATIC)
foreach(module ${MODULES})
    get_target_property(sources ${module} INTERFACE_SOURCES)
    if(sources)
        target_sources(fpw_juce PRIVATE ${sources})
        set_property(TARGET ${module} PROPERTY INTERFACE_SOURCES "")
    endif()
    target_link_libraries(fpw_juce PUBLIC ${module})
endforeach()
target_link_libraries(fpw_juce PUBLIC juce::juce_recommended_config_flags ${CMAKE_DL_LIBS})
target_compile_definitions(fpw_juce PUBLIC
    JUCE_PLUGINHOST_AU=1 # braucht nur Toxic Biohazard
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
set_target_properties(fpw_juce PROPERTIES POSITION_INDEPENDENT_CODE TRUE VISIBILITY_INLINES_HIDDEN TRUE
    C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden OBJC_VISIBILITY_PRESET hidden OBJCXX_VISIBILITY_PRESET hidden)

function(fpw_plugin target product flname code maker effect gate group sidechain)
    if(effect)
        set(synth FALSE)
        set(type kAudioUnitType_Effect)
    else()
        set(synth TRUE)
        set(type kAudioUnitType_MusicDevice)
    endif()
    juce_add_plugin(${target}
        PRODUCT_NAME "${product}"
        COMPANY_NAME "Image-Line"
        BUNDLE_ID "io.github.fl-plugin-wrapper.${target}"
        PLUGIN_MANUFACTURER_CODE ${maker}
        PLUGIN_CODE ${code}
        FORMATS ${FORMATS}
        IS_SYNTH ${synth}
        NEEDS_MIDI_INPUT ${synth}
        AU_MAIN_TYPE ${type}
        COPY_PLUGIN_AFTER_BUILD FALSE) # das macht das Installationspaket
    target_link_libraries(${target} PUBLIC fpw_juce)
    if(APPLE)
        target_link_options(${target}_AU PRIVATE "LINKER:-dead_strip") # nur mitnehmen, was gebraucht wird
    endif()
    if(group STREQUAL "bridge") # laeuft vollstaendig im FL-Studio-AU
        target_sources(${target} PRIVATE toxic/src/Plugin.cpp)
        if(APPLE)
            target_sources(${target} PRIVATE toxic/src/FlWindows.mm)
        endif()
        return()
    endif()
    target_sources(${target} PRIVATE src/Plugin.cpp src/PluginEngine.cpp)
    if(APPLE)
        target_sources(${target} PRIVATE src/NativeView.mm)
    endif()
    target_compile_definitions(${target} PUBLIC "FPW_NAME=\"${flname}\"" FPW_EFFECT=${effect} FPW_GATE=${gate} FPW_SIDECHAIN=${sidechain})
endfunction()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/plugins.txt")
file(STRINGS plugins.txt LINES REGEX "^[^#]")
foreach(line ${LINES})
    string(REPLACE "|" ";" fields "${line}")
    fpw_plugin(${fields})
endforeach()

option(FPW_TEST "Offline-Tests bauen" OFF)
if(FPW_TEST)
    foreach(t FLEX TransistorBass LowLifter Harmor GrossBeat Sytrus Maximus Vocodex)
        add_executable(test_${t} test/offline_test.cpp)
        target_link_libraries(test_${t} PRIVATE ${t})
        target_include_directories(test_${t} PRIVATE $<TARGET_PROPERTY:${t},INCLUDE_DIRECTORIES>)
        target_compile_definitions(test_${t} PRIVATE $<TARGET_PROPERTY:${t},COMPILE_DEFINITIONS>)
    endforeach()
    add_executable(test_sidechain test/sidechain_test.cpp)
    target_link_libraries(test_sidechain PRIVATE Vocodex)
    target_include_directories(test_sidechain PRIVATE $<TARGET_PROPERTY:Vocodex,INCLUDE_DIRECTORIES>)
    target_compile_definitions(test_sidechain PRIVATE $<TARGET_PROPERTY:Vocodex,COMPILE_DEFINITIONS>)
    target_compile_definitions(ToxicBiohazard PUBLIC FPW_TOXIC_TEST=1)
    add_executable(test_toxic test/toxic_test.cpp)
    target_link_libraries(test_toxic PRIVATE ToxicBiohazard)
    target_include_directories(test_toxic PRIVATE toxic/src $<TARGET_PROPERTY:ToxicBiohazard,INCLUDE_DIRECTORIES>)
    target_compile_definitions(test_toxic PRIVATE $<TARGET_PROPERTY:ToxicBiohazard,COMPILE_DEFINITIONS>)
endif()
