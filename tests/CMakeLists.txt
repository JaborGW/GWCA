add_executable(gwca_bind_test BindTest.cpp)
target_include_directories(gwca_bind_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_definitions(gwca_bind_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
add_dependencies(gwca_bind_test gwca_open)
add_test(NAME bind COMMAND gwca_bind_test "$<TARGET_FILE:gwca_open>")

# Links the dll's own objects, so it runs the real lookups; see PatternTests.cpp.
add_executable(gwca_pattern_tests PatternTests.cpp "${GENERATED}/Stubs.cpp")
target_link_libraries(gwca_pattern_tests PRIVATE gwca_core)

# The compile-time contracts (include/GWCA/Utilities/Contracts.h, docs/contracts.md) are clang's.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    # Every public header in one file, warnings as errors: a header's own wrapper calling a game-thread function must
    # carry the marker too. A manager header and its stdlib adapter define the same functions: consumers include one.
    # Not every header includes what it uses: managers come first, as in a consumer; then any directory not listed.
    set(headers "")
    foreach(dir IN ITEMS stdlib Managers Context GameEntities GameContainers Constants Packets Utilities *)
        file(GLOB dir_headers RELATIVE "${PROJECT_SOURCE_DIR}/include" CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/include/GWCA/${dir}/*.h")
        list(APPEND headers ${dir_headers})
    endforeach()
    list(REMOVE_DUPLICATES headers)
    set(all_headers "")
    foreach(header IN LISTS headers)
        get_filename_component(name "${header}" NAME)
        if(NOT (header MATCHES "^GWCA/Managers/" AND EXISTS "${PROJECT_SOURCE_DIR}/include/GWCA/stdlib/${name}"))
            string(APPEND all_headers "#include <${header}>\n")
        endif()
    endforeach()
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/AllHeaders.cpp" CONTENT "${all_headers}")
    add_library(gwca_header_check OBJECT "${CMAKE_CURRENT_BINARY_DIR}/AllHeaders.cpp")
    target_include_directories(gwca_header_check PRIVATE "${PROJECT_SOURCE_DIR}/include")
    target_compile_definitions(gwca_header_check PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(gwca_header_check PRIVATE -Wall -Wextra -Wthread-safety -Werror)

    # clang -verify: the warnings each test file marks with expected-warning, and no others.
    set(contract_flags -std=c++23 -DNOMINMAX -DWIN32_LEAN_AND_MEAN "-I${PROJECT_SOURCE_DIR}/include" -Xclang -verify)
    add_test(NAME contracts_threads COMMAND "${CMAKE_CXX_COMPILER}" ${contract_flags} -fsyntax-only -Wthread-safety
             "${CMAKE_CURRENT_SOURCE_DIR}/contracts/ThreadRoles.cpp")
    # ipa=none: each call is checked against its declared contract, not against the header's inlined body.
    add_test(NAME contracts_nullability COMMAND "${CMAKE_CXX_COMPILER}" ${contract_flags} --analyze
             -Xclang -analyzer-checker=nullability -Xclang -analyzer-config -Xclang ipa=none
             -o "${CMAKE_CURRENT_BINARY_DIR}/Nullability.plist" "${CMAKE_CURRENT_SOURCE_DIR}/contracts/Nullability.cpp")
endif()

# A getter or game-thread function arriving with new upstream headers fails here until tools/apply_contracts.py marks it.
add_test(NAME contracts_applied COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/apply_contracts.py" "${PROJECT_SOURCE_DIR}/include" --check)

# Our headers may add contracts but never change the C ABI: compared with upstream's own (a pristine copy, such as the
# one GWToolboxpp vendors).
set(GWCA_UPSTREAM_INCLUDE "${PROJECT_SOURCE_DIR}/../GWToolboxpp/Dependencies/GWCA/include" CACHE PATH "upstream GWCA headers the ABI check compares with")
if(EXISTS "${GWCA_UPSTREAM_INCLUDE}/GWCA/RuntimeLayout.h")
    add_test(NAME abi COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/check_abi.py" "${PROJECT_SOURCE_DIR}/include" "${GWCA_UPSTREAM_INCLUDE}")
else()
    message(STATUS "no upstream headers at ${GWCA_UPSTREAM_INCLUDE}: the ABI check won't run")
endif()

set(GWCA_TEST_CLIENT "${PROJECT_SOURCE_DIR}/test-data/Gw.exe" CACHE FILEPATH "client the pattern tests run against")
if(EXISTS "${GWCA_TEST_CLIENT}")
    add_test(NAME patterns COMMAND gwca_pattern_tests "${GWCA_TEST_CLIENT}")
else()
    message(STATUS "no client at ${GWCA_TEST_CLIENT}: the pattern tests won't run")
endif()
