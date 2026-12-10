# TK4CPP::Scheduler - Quartz-style job scheduler (UTC, SQLite persistence).
# Needs the Thread module (ThreadPoolAdapter) and SQLite3.

option(TK4CPP_SCHEDULER_BUILD_EXAMPLES "Build the Scheduler examples" OFF)

find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)

# Optional Crypto support. When TK4CPP::Crypto is part of the build, the execution-id nonce comes from
# TK4CPP::Crypto::randomBytes() (OpenSSL RAND_bytes) instead of std::random_device. Crypto is then listed in
# MODULE_DEPENDS so the installed package loads it, and OpenSSL 3.0 is needed. Without Crypto, behaviour is unchanged.
set(_scheduler_deps Thread)
if(TK4CPP_BUILD_CRYPTO)
    list(APPEND _scheduler_deps Crypto)
endif()

tk4cpp_add_module(
    NAME             Scheduler
    DESCRIPTION      "TK4CPP Quartz-style job scheduler: cron/interval/one-shot triggers, UTC, SQLite persistence"
    SOURCES          src/CronExpression.cpp
                     src/Trigger.cpp
                     src/Executor.cpp
                     src/RamJobStore.cpp
                     src/SqliteJobStore.cpp
                     src/JobScheduler.cpp
                     src/ThreadPoolAdapter.cpp
    MODULE_DEPENDS   ${_scheduler_deps}
    PRIVATE_LINK     Threads::Threads SQLite::SQLite3
    PRIVATE_PACKAGES Threads SQLite3
)

if(TK4CPP_BUILD_CRYPTO)
    foreach(_sched_target IN ITEMS TK4CPP_Scheduler TK4CPP_Scheduler_static)
        if(TARGET ${_sched_target})
            target_compile_definitions(${_sched_target} PRIVATE TK4CPP_SCHEDULER_WITH_CRYPTO=1)
        endif()
    endforeach()
endif()

if(TK4CPP_SCHEDULER_BUILD_EXAMPLES AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/CMakeLists.txt")
    add_subdirectory(examples)
endif()
