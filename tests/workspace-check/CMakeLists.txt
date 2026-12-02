cmake_minimum_required(VERSION 3.21)
project(VideoEditorWorkspaceCheck LANGUAGES CXX)

find_package(Qt6 REQUIRED COMPONENTS Widgets Test Multimedia)
find_package(Mlt7 CONFIG REQUIRED)
find_path(MLT_PTHREAD_INCLUDE_DIR NAMES pthread.h
    HINTS "${Mlt7_DIR}/../../.." PATH_SUFFIXES include REQUIRED)

set(editor "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(workspace_sources "${editor}/TimelineProject.cpp" "${editor}/TimelineWorkspace.cpp"
    "${editor}/TimelineEffectDialogs.cpp" "${editor}/TimelineExport.cpp" "${editor}/TimelineRender.cpp"
    "${editor}/TimelineInspector.cpp" "${editor}/TimelineCaptions.cpp"
    "${editor}/TimelineMediaTools.cpp" "${editor}/TimelineVoice.cpp"
    "${editor}/VideoEditor.qrc")
add_executable(VideoEditorWorkspaceCheck main.cpp ${workspace_sources})
set_target_properties(VideoEditorWorkspaceCheck PROPERTIES AUTORCC ON)
target_include_directories(VideoEditorWorkspaceCheck PRIVATE "${editor}" "${MLT_PTHREAD_INCLUDE_DIR}")
target_compile_features(VideoEditorWorkspaceCheck PRIVATE cxx_std_20)
target_link_libraries(VideoEditorWorkspaceCheck PRIVATE Qt6::Widgets Qt6::Test Qt6::Multimedia Mlt7::mlt++)

add_executable(VideoEditorAssetCheck assets.cpp ${workspace_sources}
    "${editor}/VideoEditorWindow.cpp" "${editor}/VideoEditorWindow.h" "${editor}/VideoEditorWindow.ui")
set_target_properties(VideoEditorAssetCheck PROPERTIES AUTOMOC ON AUTORCC ON AUTOUIC ON)
target_compile_definitions(VideoEditorAssetCheck PRIVATE VIDEO_EDITOR_HAS_MLT)
target_include_directories(VideoEditorAssetCheck PRIVATE "${editor}" "${MLT_PTHREAD_INCLUDE_DIR}")
target_compile_features(VideoEditorAssetCheck PRIVATE cxx_std_20)
target_link_libraries(VideoEditorAssetCheck PRIVATE Qt6::Widgets Qt6::Test Qt6::Multimedia Mlt7::mlt++)
