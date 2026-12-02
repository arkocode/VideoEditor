cmake_minimum_required(VERSION 3.21)
project(VideoEditorEngineSmoke LANGUAGES CXX)

find_package(Mlt7 CONFIG REQUIRED)
add_executable(VideoEditorEngineSmoke main.cpp)
target_compile_features(VideoEditorEngineSmoke PRIVATE cxx_std_20)
target_link_libraries(VideoEditorEngineSmoke PRIVATE Mlt7::mlt++)
if(MSVC)
    find_path(MLT_PTHREAD_INCLUDE_DIR NAMES pthread.h
        HINTS "${Mlt7_DIR}/../../.." "${_VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}"
        PATH_SUFFIXES include REQUIRED)
    target_include_directories(VideoEditorEngineSmoke PRIVATE "${MLT_PTHREAD_INCLUDE_DIR}")
endif()
