cmake_minimum_required(VERSION 3.16)
project(lab3_router LANGUAGES CXX)

find_package(Threads REQUIRED)

add_executable(router
    src/schedule.cpp
    src/router/index.cpp
    src/router/main.cpp
    src/router/router.cpp
    src/router/search_static.cpp
    src/router/search_dynamic.cpp
)
target_include_directories(router PRIVATE src)
target_compile_features(router PRIVATE cxx_std_20)
target_link_libraries(router PRIVATE Threads::Threads)
set_target_properties(router PROPERTIES CXX_EXTENSIONS OFF)
