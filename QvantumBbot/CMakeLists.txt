cmake_minimum_required(VERSION 3.16)
project(QvantumMusicBot CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

add_executable(qvantum_bot main.cpp)

target_link_libraries(qvantum_bot PRIVATE
    winhttp
    Threads::Threads
)
