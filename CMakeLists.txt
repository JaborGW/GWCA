cmake_minimum_required(VERSION 3.24)
project(gwca_open LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/bin/$<CONFIG>")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/bin/$<CONFIG>")

find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_library(minhook STATIC
    Dependencies/minhook/src/buffer.c
    Dependencies/minhook/src/hook.c
    Dependencies/minhook/src/trampoline.c
    Dependencies/minhook/src/hde/hde32.c)
target_include_directories(minhook PUBLIC Dependencies/minhook/include)

# Every export src/ doesn't define yet gets a stub, so consumers bind (BindGWCA needs all of them) and fail softly.
file(GLOB_RECURSE GWCA_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)
file(GLOB_RECURSE GWCA_HEADERS CONFIGURE_DEPENDS include/*.h)
set(GENERATED "${PROJECT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GENERATED}")
add_custom_command(
    OUTPUT "${GENERATED}/Stubs.cpp" "${GENERATED}/GWCA_All.h"
    COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/gen_exports.py" "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src" "${GENERATED}/Stubs.cpp"
    DEPENDS "${PROJECT_SOURCE_DIR}/tools/gen_exports.py" ${GWCA_SOURCES} ${GWCA_HEADERS}
    COMMENT "generating export stubs"
    VERBATIM)

add_library(gwca_core OBJECT ${GWCA_SOURCES} "${GENERATED}/GWCA_All.h")
target_include_directories(gwca_core PUBLIC include src "${GENERATED}")
# Built like a consumer (no GWCA_BUILD_EXPORTS), so the headers' inline C++ wrappers exist and call through the table the
# dll binds to itself; only GWCA_API changes, to export the C functions instead of importing them.
target_compile_definitions(gwca_core PUBLIC "GWCA_API=__attribute__((dllexport))" NOMINMAX WIN32_LEAN_AND_MEAN)
# For our own sources (consumers choose their own): the contracts (docs/contracts.md), printf formats, and cheap runtime
# checks: libc++'s fast hardening (std container bounds, empty optionals), stack canaries, zeroed locals. Debug builds
# also trap on null dereferences and out-of-bounds array indexing. Before the -Wno- options, which must win over -Wextra.
target_compile_options(gwca_core PRIVATE -Wall -Wextra -Wthread-safety -Wformat -Wformat-security
    -fstack-protector-strong -ftrivial-auto-var-init=zero
    $<$<CONFIG:Debug>:-fsanitize=bounds,null,return,unreachable,vla-bound,builtin -fsanitize-trap=all>)
target_compile_definitions(gwca_core PRIVATE _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST)
target_compile_options(gwca_core PUBLIC -Wno-unused-parameter -Wno-microsoft-cast -Wno-return-type-c-linkage)
target_link_libraries(gwca_core PUBLIC minhook winmm)

add_library(gwca_open SHARED "${GENERATED}/Stubs.cpp")
set_target_properties(gwca_open PROPERTIES PREFIX "")
# Object library, so every export (and DllMain) ends up in the dll; the pattern tests link the same objects.
target_link_libraries(gwca_open PRIVATE gwca_core)

enable_testing()
add_subdirectory(tests)
