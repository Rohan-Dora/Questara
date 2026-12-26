cmake_minimum_required(VERSION 3.22.1)
project(questara CXX)
add_library(questara SHARED game.cpp)
target_link_libraries(questara GLESv3 log)
