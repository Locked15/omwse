cmake_minimum_required(VERSION 3.21)
project(OMWSEMyGUI LANGUAGES CXX)
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The integration currently targets MSVC x64")
endif()

# Use the release's source list, SDK headers (including its UString fix),
# FreeType and runtime. Compile the engine only once for both configurations.
include("${MYGUI_ROOT}/MyGUIEngine/MyGUIEngine.list")
list(REMOVE_ITEM SOURCE_FILES src/MyGUI_Gui.cpp)
list(TRANSFORM SOURCE_FILES PREPEND "${MYGUI_ROOT}/MyGUIEngine/")
add_library(engine OBJECT ${SOURCE_FILES} "${CMAKE_BINARY_DIR}/MyGUI_Gui.cpp")
target_compile_features(engine PRIVATE cxx_std_17)
target_compile_definitions(engine PUBLIC MYGUI_BUILD MYGUI_DISABLE_PLUGINS MYGUI_USE_FREETYPE NOMINMAX)
if(OMWSE_NO_OBSOLETE)
    target_compile_definitions(engine PUBLIC MYGUI_DONT_USE_OBSOLETE)
endif()
target_include_directories(engine PUBLIC "${MYGUI_HEADERS}" "${MYGUI_ROOT}/MyGUIEngine/include"
    "${SDK}/include" "${SDK}/include/freetype2")
target_compile_options(engine PUBLIC /utf-8 /EHsc)
target_precompile_headers(engine PRIVATE <MyGUI_Precompiled.h>)

foreach(variant IN ITEMS production trial)
    add_library(${variant} SHARED plugin.cpp)
    target_compile_features(${variant} PRIVATE cxx_std_20)
    target_link_libraries(${variant} PRIVATE engine "${BRIDGE}" "${SDK}/lib/freetype.lib"
        bcrypt ntdll userenv ws2_32 synchronization advapi32 winmm)
    if(variant STREQUAL trial)
        target_compile_definitions(trial PRIVATE OMWSE_TEST)
    endif()
    set_target_properties(${variant} PROPERTIES OUTPUT_NAME MyGUIEngine
        RUNTIME_OUTPUT_DIRECTORY "${OUTPUT}/${variant}"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/${variant}")
endforeach()
