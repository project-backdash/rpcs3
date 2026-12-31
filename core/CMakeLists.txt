cmake_minimum_required(VERSION 3.24)
project(PbdCore LANGUAGES CXX)

# Builds core alone: the emulator is never configured and nothing is downloaded.
get_filename_component(PBD_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
find_package(Threads REQUIRED)

add_library(pbd_core_options INTERFACE)
target_include_directories(pbd_core_options INTERFACE "${PBD_ROOT}/rpcs3" "${PBD_ROOT}")
target_compile_definitions(pbd_core_options INTERFACE NOMINMAX _ENABLE_EXTENDED_ALIGNED_STORAGE)
if(MSVC)
    target_compile_options(pbd_core_options INTERFACE /W4 /WX /wd4324 /permissive- /utf-8 /EHsc /constexpr:steps16777216)
else()
    target_compile_options(pbd_core_options INTERFACE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror)
    # Visual C++'s /W4 refuses a local name that hides another one, so GCC does too.
    target_compile_options(pbd_core_options INTERFACE $<$<CXX_COMPILER_ID:GNU>:-Wshadow=local>)
endif()

# Each header is the only include of its own unit, so a header that misses an include fails to compile.
file(GLOB_RECURSE PBD_HEADERS CONFIGURE_DEPENDS "${PBD_ROOT}/rpcs3/Emu/PBD/core/*.h" "${PBD_ROOT}/rpcs3/Emu/PBD/core/*.hpp")
set(PBD_HEADER_UNITS)
foreach(header IN LISTS PBD_HEADERS)
    file(RELATIVE_PATH include_path "${PBD_ROOT}/rpcs3" "${header}")
    string(MAKE_C_IDENTIFIER "${include_path}" unit_name)
    set(unit "${CMAKE_CURRENT_BINARY_DIR}/headers/${unit_name}.cpp")
    file(GENERATE OUTPUT "${unit}" CONTENT "#include \"${include_path}\"\n")
    list(APPEND PBD_HEADER_UNITS "${unit}")
endforeach()
add_library(pbd_core STATIC ${PBD_HEADER_UNITS})
target_link_libraries(pbd_core PUBLIC pbd_core_options Threads::Threads)

# A host chooses its SHA-256 and zstd providers; the example links the repository's SHA-256 and an installed zstd.
set(PBD_CORE_ZSTD_LIBRARY "" CACHE FILEPATH "Installed zstd library")
if(NOT PBD_CORE_ZSTD_LIBRARY)
    find_library(PBD_CORE_ZSTD_LIBRARY_FOUND NAMES zstd libzstd PATHS "${PBD_ROOT}/build/lib/Release-x64")
    set(PBD_CORE_ZSTD_LIBRARY "${PBD_CORE_ZSTD_LIBRARY_FOUND}")
endif()
if(NOT EXISTS "${PBD_CORE_ZSTD_LIBRARY}")
    message(FATAL_ERROR "Set PBD_CORE_ZSTD_LIBRARY to an installed zstd library")
endif()
add_library(pbd_example_crypto STATIC "${PBD_ROOT}/rpcs3/Crypto/sha256.cpp")
target_include_directories(pbd_example_crypto PRIVATE "${PBD_ROOT}/rpcs3")
target_compile_features(pbd_example_crypto PRIVATE cxx_std_20)

# Core's own sources read the environment and write files through the host, so they are built together with one.
file(GLOB_RECURSE PBD_CORE_SOURCES CONFIGURE_DEPENDS "${PBD_ROOT}/rpcs3/Emu/PBD/core/*.cpp")
add_library(pbd_example_host STATIC example_host.cpp ${PBD_CORE_SOURCES}
    "${PBD_ROOT}/rpcs3/Emu/PBD/platform/pbd_environment.cpp"
    "${PBD_ROOT}/rpcs3/Emu/PBD/platform/pbd_file_host.cpp"
    "${PBD_ROOT}/rpcs3/Emu/PBD/platform/pbd_diagnostic_file.cpp"
    "${PBD_ROOT}/rpcs3/Emu/PBD/platform/pbd_host.cpp"
    "${PBD_ROOT}/rpcs3/Emu/PBD/platform/pbd_host_metrics.cpp"
    "${PBD_ROOT}/rpcs3/Emu/PBD/platform/pbd_peer_key_pipe.cpp")
target_include_directories(pbd_example_host SYSTEM PRIVATE "${PBD_ROOT}/3rdparty/zstd/zstd/lib")
target_compile_definitions(pbd_example_host PRIVATE PBD_EXTERNAL_PLATFORM_QUERY)
target_link_libraries(pbd_example_host PUBLIC pbd_core pbd_example_crypto "${PBD_CORE_ZSTD_LIBRARY}")
if(WIN32)
    target_link_libraries(pbd_example_host PUBLIC ws2_32 advapi32)
endif()
add_executable(pbd_core_example example.cpp)
target_link_libraries(pbd_core_example PRIVATE pbd_example_host)
enable_testing()
add_test(NAME core_example COMMAND pbd_core_example)

option(PBD_CORE_BUILD_TESTS "Build the core tests against an installed GoogleTest" ON)
if(PBD_CORE_BUILD_TESTS)
    set(PBD_CORE_GTEST_INCLUDE_DIR "" CACHE PATH "GoogleTest include directory")
    set(PBD_CORE_GTEST_LIBRARY "" CACHE FILEPATH "GoogleTest library")
    if(PBD_CORE_GTEST_INCLUDE_DIR AND PBD_CORE_GTEST_LIBRARY)
        add_library(pbd_core_gtest UNKNOWN IMPORTED)
        set_target_properties(pbd_core_gtest PROPERTIES IMPORTED_LOCATION "${PBD_CORE_GTEST_LIBRARY}" INTERFACE_INCLUDE_DIRECTORIES "${PBD_CORE_GTEST_INCLUDE_DIR}")
    else()
        find_package(GTest REQUIRED)
        add_library(pbd_core_gtest ALIAS GTest::gtest)
    endif()
    include(tests.cmake)
    list(TRANSFORM PBD_CORE_TESTS PREPEND "${PBD_ROOT}/rpcs3/tests/pbd/")
    add_executable(pbd_core_tests ${PBD_CORE_TESTS} test_main.cpp)
    target_compile_definitions(pbd_core_tests PRIVATE GTEST_HAS_EXCEPTIONS=0)
    target_link_libraries(pbd_core_tests PRIVATE pbd_example_host pbd_core_gtest)
    if(MSVC)
        # A header's local name may be the same as one that a test file declares for itself.
        target_compile_options(pbd_core_tests PRIVATE /wd4459)
    endif()
    add_test(NAME core_behavior COMMAND pbd_core_tests)

    # Programs that give the readers of other people's data whatever bytes they are handed. Clang's fuzzer makes those bytes
    # up. Without it each target reads the seeds once, as a test.
    # Supply -fsanitize=fuzzer-no-link in both CMAKE_C_FLAGS and CMAKE_CXX_FLAGS when enabling this option.
    # It instruments the linked reader code as well as the drivers, without replacing main in the other programs.
    option(PBD_CORE_FUZZER "Link the fuzz targets with Clang's fuzzer" OFF)
    set(PBD_FUZZ_SEEDS "${CMAKE_CURRENT_BINARY_DIR}/fuzz-seeds")
    add_executable(pbd_fuzz_seeds fuzz/seeds.cpp)
    target_link_libraries(pbd_fuzz_seeds PRIVATE pbd_example_host pbd_core_gtest)
    add_test(NAME fuzz_seed_reuse COMMAND pbd_fuzz_seeds --check-reuse)
    add_test(NAME fuzz_seeds COMMAND pbd_fuzz_seeds "${PBD_FUZZ_SEEDS}")
    set_tests_properties(fuzz_seeds PROPERTIES FIXTURES_SETUP fuzz_seeds)
    foreach(target link peer replay spectator text viewer)
        add_executable(pbd_fuzz_${target} fuzz/${target}.cpp)
        target_link_libraries(pbd_fuzz_${target} PRIVATE pbd_example_host pbd_core_gtest)
        if(PBD_CORE_FUZZER)
            target_link_options(pbd_fuzz_${target} PRIVATE -fsanitize=fuzzer)
        else()
            target_sources(pbd_fuzz_${target} PRIVATE fuzz/run_files.cpp)
            add_test(NAME fuzz_${target} COMMAND pbd_fuzz_${target} --fixed "${PBD_FUZZ_SEEDS}/${target}")
            set_tests_properties(fuzz_${target} PROPERTIES FIXTURES_REQUIRED fuzz_seeds)
        endif()
    endforeach()

    # The timestamp policy comes from the environment a process starts with, so each setting gets its own process.
    add_executable(pbd_timestamp_test timestamp_test.cpp)
    target_link_libraries(pbd_timestamp_test PRIVATE pbd_example_host)
    function(check_timestamp name setting expected)
        add_test(NAME timestamp_${name} COMMAND pbd_timestamp_test "${expected}")
        set_tests_properties(timestamp_${name} PROPERTIES ENVIRONMENT_MODIFICATION "PBD_BATTLE_CLOCK=${setting}")
    endfunction()
    check_timestamp(unset   "unset:"    varying)
    check_timestamp(empty   "set:"      varying)
    check_timestamp(zero    "set:0"     varying)
    check_timestamp(one     "set:1"     constant)
    check_timestamp(two     "set:2"     constant)
    check_timestamp(double  "set:00"    constant)
    check_timestamp(text    "set:true"  constant)
endif()
