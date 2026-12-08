# Consumer project for TK4CPP::CSV: builds against an installed TK4CPP package.
#
#   cmake -S examples/csv-consumer -B build -DCMAKE_PREFIX_PATH=<TK4CPP install prefix>
#   cmake --build build && ./build/csv_consumer
cmake_minimum_required(VERSION 3.23)
project(csv_consumer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(TK4CPP REQUIRED COMPONENTS CSV)

add_executable(csv_consumer main.cpp)
target_link_libraries(csv_consumer PRIVATE TK4CPP::CSV)
