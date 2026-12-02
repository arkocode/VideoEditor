cmake_minimum_required(VERSION 3.21)
project(TimelineProjectCheck LANGUAGES CXX)

find_package(Qt6 REQUIRED COMPONENTS Core)
add_executable(TimelineProjectCheck main.cpp ../../TimelineProject.cpp)
target_include_directories(TimelineProjectCheck PRIVATE ../..)
target_compile_features(TimelineProjectCheck PRIVATE cxx_std_17)
target_link_libraries(TimelineProjectCheck PRIVATE Qt6::Core)
