add_executable(gwca_bind_test BindTest.cpp)
target_include_directories(gwca_bind_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_definitions(gwca_bind_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
add_dependencies(gwca_bind_test gwca_open)
add_test(NAME bind COMMAND gwca_bind_test "$<TARGET_FILE:gwca_open>")

# Links the dll's own objects, so it runs the real lookups; see PatternTests.cpp.
add_executable(gwca_pattern_tests PatternTests.cpp "${GENERATED}/Stubs.cpp")
target_link_libraries(gwca_pattern_tests PRIVATE gwca_core)

set(GWCA_TEST_CLIENT "${PROJECT_SOURCE_DIR}/test-data/Gw.exe" CACHE FILEPATH "client the pattern tests run against")
if(EXISTS "${GWCA_TEST_CLIENT}")
    add_test(NAME patterns COMMAND gwca_pattern_tests "${GWCA_TEST_CLIENT}")
else()
    message(STATUS "no client at ${GWCA_TEST_CLIENT}: the pattern tests won't run")
endif()
