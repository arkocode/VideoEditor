cmake_minimum_required(VERSION 3.24)
project(VideoEditor VERSION 0.1.0 LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "VideoEditor requires Windows x64 and the Microsoft C++ toolchain.")
endif()

set(MLT_SDK "${CMAKE_CURRENT_SOURCE_DIR}/.deps/mlt" CACHE PATH "Directory containing the Windows x64 MLT SDK")
find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Multimedia Svg)
find_package(Mlt7 CONFIG REQUIRED PATHS "${MLT_SDK}" NO_DEFAULT_PATH)
find_path(MLT_PTHREAD_INCLUDE_DIR NAMES pthread.h PATHS "${MLT_SDK}/include" NO_DEFAULT_PATH REQUIRED)

qt_add_executable(VideoEditor WIN32
    main.cpp VideoEditorWindow.cpp VideoEditorWindow.h VideoEditorWindow.ui VideoEditor.qrc
    TimelineProject.cpp TimelineWorkspace.cpp TimelineEffectDialogs.cpp TimelineExport.cpp
    TimelineRender.cpp TimelineInspector.cpp TimelineCaptions.cpp TimelineMediaTools.cpp TimelineVoice.cpp)
set_target_properties(VideoEditor PROPERTIES AUTOMOC ON AUTORCC ON AUTOUIC ON)
target_compile_features(VideoEditor PRIVATE cxx_std_20)
target_compile_options(VideoEditor PRIVATE /utf-8)
target_compile_definitions(VideoEditor PRIVATE VIDEO_EDITOR_HAS_MLT VIDEO_EDITOR_VERSION="${PROJECT_VERSION}")
target_include_directories(VideoEditor PRIVATE "${MLT_PTHREAD_INCLUDE_DIR}")
target_link_libraries(VideoEditor PRIVATE Qt6::Widgets Qt6::Multimedia Qt6::Svg Mlt7::mlt++)

file(GLOB mlt_runtime CONFIGURE_DEPENDS "${MLT_SDK}/*.dll")
add_custom_command(TARGET VideoEditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${mlt_runtime} "$<TARGET_FILE_DIR:VideoEditor>"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${MLT_SDK}/lib/mlt" "$<TARGET_FILE_DIR:VideoEditor>/lib/mlt"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${MLT_SDK}/share/mlt" "$<TARGET_FILE_DIR:VideoEditor>/share/mlt"
    VERBATIM)
