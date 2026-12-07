# Benchmark of the insert path (TK4CPP::DB against raw SQLite3). Not part of the default build:
# enable with -DTK4CPP_DB_BUILD_BENCH=ON, and build in Release.
add_executable(TK4CPP_DB_bench DbBench.cpp)
target_compile_features(TK4CPP_DB_bench PRIVATE cxx_std_23)
target_link_libraries(TK4CPP_DB_bench PRIVATE TK4CPP::DB ${_sqlite_target})
