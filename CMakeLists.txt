# ooidget-core: Ooidget's core, the reuse base of its hosts: a headless implementation of the spec (whose prose is normative). It reads components, keeps a widget's state,
# evaluates its expressions (ECMAScript on QuickJS) and lays it out, with its motions and tokens, into a draw list (or the
# page's SVG). Nothing of a canvas or a window: a host draws what it gives.
#
#   ooidget_core       the core (Core.h)                     ooidget_plugins   extensions' loader (plugin/ooidget_plugin.h)
#   ooidget_glyphink   a glyph's ink from its outlines       ooidget_c         the C API, a shared library (include/ooidget.h)
#
# In a project:   add_subdirectory(<ooidget-core> ${CMAKE_BINARY_DIR}/ooidget-core)   then link ooidget_core.
# On its own:     cmake -B build && cmake --build build --config Release && build\Release\ooidget_core_tests.exe
# On the web:     node wasm/build.mjs (WebAssembly, by emcc)
# Shared (Linux): -D OOIDGET_SHARED=ON - the three in one libooidget-core.so.0 (Ooidget::core), installed into Ooidget.framework
# with its headers and CMake package (cmake/OoidgetShared.cmake)
cmake_minimum_required(VERSION 3.22)
# The version: the one place (oo_version() returns it; Semantic Versioning, and CHANGELOG.md's).
project(ooidget_core VERSION 0.1.0 LANGUAGES C CXX)
include(FetchContent)
# Every dependency is pinned to a commit (GIT_TAG <sha>, its release in a comment): a moved or re-tagged release cannot change a build.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/OoidgetShared.cmake")
if(UNIX AND NOT APPLE)   # (the C API is a shared library: the static code in it position-independent, as ooidget-native sets it and macOS's always is)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    FetchContent_Declare(nlohmann_json GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG 9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03)   # v3.11.3
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# HarfBuzz, for a glyph's ink and advance from its font's outlines, variations applied (GlyphInk.h): its sources only. A host
# that links another HarfBuzz (a Skia frame) defines ooidget_harfbuzz first - never two in one program.
if(NOT TARGET ooidget_harfbuzz)
    FetchContent_Declare(harfbuzz GIT_REPOSITORY https://github.com/harfbuzz/harfbuzz.git
        GIT_TAG 22f77d48abc35c1e053d02f1ada0d8f1ce1b8423 SOURCE_SUBDIR none)   # 11.4.5
    FetchContent_MakeAvailable(harfbuzz)
    add_library(ooidget_harfbuzz STATIC "${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc")
    target_include_directories(ooidget_harfbuzz PUBLIC "${harfbuzz_SOURCE_DIR}/src")
    if(MSVC)
        target_compile_options(ooidget_harfbuzz PRIVATE /utf-8 /bigobj)
    endif()
endif()
add_library(ooidget_glyphink ${OOIDGET_LIBRARY_KIND} GlyphInk.cpp)
target_include_directories(ooidget_glyphink PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(ooidget_glyphink PUBLIC cxx_std_20)
target_compile_definitions(ooidget_glyphink PUBLIC NOMINMAX UNICODE _UNICODE)
target_link_libraries(ooidget_glyphink PRIVATE ooidget_harfbuzz)

# The core and what runs its scripts. A host that only draws (glyph ink, the shared headers) asks for none of it.
option(OOIDGET_CORE_SCRIPT "Build the core itself (QuickJS fetched)" ON)
if(OOIDGET_CORE_SCRIPT)
    set(QJS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(QJS_BUILD_CLI_STATIC OFF CACHE BOOL "" FORCE)
    set(QJS_BUILD_CLI_WITH_MIMALLOC OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(quickjs GIT_REPOSITORY https://github.com/quickjs-ng/quickjs.git
        GIT_TAG 1ab8676f4b6d6d669baeb5f21790fb9734636a20)   # v0.16.2
    FetchContent_MakeAvailable(quickjs)
    include("${CMAKE_CURRENT_SOURCE_DIR}/quickjs-atom-patch.cmake")
    ooidget_patch_quickjs_atom(qjs "${quickjs_SOURCE_DIR}")
    add_library(ooidget_core ${OOIDGET_LIBRARY_KIND} Core.cpp ContextMenu.cpp Decorate.cpp EditWrap.cpp TextLayout.cpp Extensions.cpp Layout.cpp Arrange.cpp OoidgetExpr.cpp Motion.cpp SvgWrite.cpp WidgetScript.cpp SpacingAudit.cpp ModuleCalls.cpp)
    target_include_directories(ooidget_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_features(ooidget_core PUBLIC cxx_std_20)
    target_link_libraries(ooidget_core PUBLIC nlohmann_json::nlohmann_json ooidget_glyphink PRIVATE qjs)
    add_library(ooidget_plugins ${OOIDGET_LIBRARY_KIND} plugin/Plugins.cpp)
    target_include_directories(ooidget_plugins PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/plugin")
    target_link_libraries(ooidget_plugins PUBLIC ooidget_core $<$<NOT:$<PLATFORM_ID:Windows>>:${CMAKE_DL_LIBS}>)
endif()

# Shared: the core's libraries as one, libooidget-core.so.0, and the framework's part of it - the library, the headers (the
# core's, the plugin interface, the C API's; nlohmann/json's, which its API takes) and the CMake package
if(OOIDGET_SHARED)
    set(components ooidget_glyphink)
    if(OOIDGET_CORE_SCRIPT)
        list(APPEND components ooidget_core ooidget_plugins)
    endif()
    ooidget_shared_library(ooidget_core_shared ooidget-core ${components})
    ooidget_install_headers(ooidget-core "${CMAKE_CURRENT_SOURCE_DIR}" *.h plugin/*.h plugin/*.hpp include/*.h)
    if(NOT nlohmann_json_SOURCE_DIR)
        message(FATAL_ERROR "OOIDGET_SHARED: nlohmann/json's sources unknown (FetchContent's nlohmann_json): its headers go in the framework")
    endif()
    install(DIRECTORY "${nlohmann_json_SOURCE_DIR}/include/" DESTINATION "${OOIDGET_FRAMEWORK_VERSION}/Headers/nlohmann-json" COMPONENT Ooidget)
    ooidget_install_package(ooidget_core_shared Core "ooidget-core;ooidget-core/plugin;ooidget-core/include;nlohmann-json" "")
    install(FILES cmake/OoidgetConfig.cmake DESTINATION "${OOIDGET_PACKAGE_DIR}" COMPONENT Ooidget)
    ooidget_install_framework_links()
endif()

# The C API: a shared library of its own, the core in it (shared: linked to libooidget-core)
if(OOIDGET_CORE_SCRIPT)
    add_library(ooidget_c SHARED CApi.cpp)
    target_compile_definitions(ooidget_c PRIVATE OOIDGET_VERSION="${PROJECT_VERSION}")
    target_include_directories(ooidget_c PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    ooidget_link_libraries(ooidget_c PRIVATE ooidget_core)
    if(MSVC)
        foreach(t ooidget_core ooidget_plugins ooidget_c)
            target_compile_options(${t} PRIVATE /utf-8)
        endforeach()
    endif()
endif()

option(OOIDGET_CORE_TESTS "Build the core's tests" ${PROJECT_IS_TOP_LEVEL})
if(OOIDGET_CORE_TESTS AND OOIDGET_CORE_SCRIPT)
    if(NOT TARGET Catch2::Catch2WithMain)
        FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git
            GIT_TAG b5373dadca40b7edc8570cf9470b9b1cb1934d40)   # v3.5.4
        FetchContent_MakeAvailable(Catch2)
    endif()
    # The core alone, nothing drawn
    add_executable(ooidget_core_tests tests/Authoring_test.cpp tests/AuthoringSvg_test.cpp tests/Core_test.cpp tests/WidgetScriptValues_test.cpp tests/SvgSubset_test.cpp
        tests/DitherStopBorrow_test.cpp tests/ScriptScope_test.cpp tests/Arrange_test.cpp tests/Conformance_test.cpp tests/Extensions_test.cpp
        tests/Plugins_test.cpp tests/ComponentResolve_test.cpp tests/Script_test.cpp tests/VectorPath_test.cpp tests/VectorPathSet_test.cpp tests/SpscLatestValue_test.cpp tests/Multiline_test.cpp tests/EditWrap_test.cpp tests/TextLayout_test.cpp tests/Selection_test.cpp tests/Decorate_test.cpp tests/DecorateBoxes_test.cpp tests/Threads_test.cpp)
    ooidget_link_libraries(ooidget_core_tests PRIVATE ooidget_core ooidget_plugins Catch2::Catch2WithMain)
    # Small cross-runtime geometry probe: no window or application dependency.
    add_executable(ooidget_core_phase_probe tests/CorePhaseTrace_probe.cpp tests/CountingAlloc.cpp)
    ooidget_link_libraries(ooidget_core_phase_probe PRIVATE ooidget_core)
    if(MSVC)
        target_compile_options(ooidget_core_phase_probe PRIVATE /utf-8)
    endif()
    add_executable(ooidget_core_phase_report_probe tests/CorePhaseReport_probe.cpp)
    ooidget_link_libraries(ooidget_core_phase_report_probe PRIVATE ooidget_core)
    if(MSVC)
        target_compile_options(ooidget_core_phase_report_probe PRIVATE /utf-8)
    endif()
    add_executable(ooidget_render_cost_report_probe tests/RenderCostReport_probe.cpp)
    ooidget_link_libraries(ooidget_render_cost_report_probe PRIVATE ooidget_core)
    add_executable(ooidget_instance_cost_probe tests/InstanceCost_probe.cpp)
    ooidget_link_libraries(ooidget_instance_cost_probe PRIVATE ooidget_core)
    add_executable(ooidget_cost_inventory_probe tests/DrawCostInventory_probe.cpp)
    ooidget_link_libraries(ooidget_cost_inventory_probe PRIVATE ooidget_core)
    add_executable(ooidget_vector_path_probe tests/VectorPath_probe.cpp)
    target_include_directories(ooidget_vector_path_probe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_features(ooidget_vector_path_probe PRIVATE cxx_std_20)
    target_link_libraries(ooidget_vector_path_probe PRIVATE nlohmann_json::nlohmann_json)
    foreach(p test_solid test_bake)   # (plugins in plain C, loaded by tests/Plugins_test.cpp)
        add_library(${p} SHARED tests/plugins/${p}.c)
        target_include_directories(${p} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/plugin")
        set_target_properties(${p} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-plugins" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-plugins")
        add_dependencies(ooidget_core_tests ${p})
    endforeach()
    # The conformance suite is ooidget-spec's, checked out beside this repository (or OOIDGET_CONFORMANCE): without it the
    # test says so loudly and is skipped - or, with this option on (CI), fails
    option(OOIDGET_CONFORMANCE_REQUIRED "A missing ooidget-spec conformance suite fails ooidget_core_tests instead of skipping the case" OFF)
    target_compile_definitions(ooidget_core_tests PRIVATE OOIDGET_CONFORMANCE_REQUIRED=$<BOOL:${OOIDGET_CONFORMANCE_REQUIRED}>)
    target_compile_definitions(ooidget_core_tests PRIVATE OOIDGET_TEST_PLUGINS="$<TARGET_FILE_DIR:test_solid>" OOIDGET_CORE_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}")
    # The C API through the shared library, as a host links it
    add_executable(ooidget_c_tests tests/CApi_test.cpp)
    target_link_libraries(ooidget_c_tests PRIVATE ooidget_c nlohmann_json::nlohmann_json Catch2::Catch2WithMain)
    target_compile_definitions(ooidget_c_tests PRIVATE OOIDGET_VERSION="${PROJECT_VERSION}")
    add_custom_command(TARGET ooidget_c_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:ooidget_c>" "$<TARGET_FILE_DIR:ooidget_c_tests>")
    # The perf suite: pages driven frame by frame, their work and every allocation counted (tests/CountingAlloc.cpp replaces
    # operator new: this program alone). tools/perfgate.mjs runs it and holds it to tests/perf.baseline.json
    add_executable(ooidget_core_perf tests/Perf_test.cpp tests/CountingAlloc.cpp)
    ooidget_link_libraries(ooidget_core_perf PRIVATE ooidget_core Catch2::Catch2WithMain)
    target_compile_definitions(ooidget_core_perf PRIVATE OOIDGET_CORE_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}")
    # The embedding examples (examples/embed), run as CTest tests below
    add_executable(ooidget_embed_c examples/embed/c/main.c)
    target_link_libraries(ooidget_embed_c PRIVATE ooidget_c)
    add_custom_command(TARGET ooidget_embed_c POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:ooidget_c>" "$<TARGET_FILE_DIR:ooidget_embed_c>")
    if(MSVC)
        foreach(t ooidget_core_tests ooidget_c_tests ooidget_core_perf)
            target_compile_options(${t} PRIVATE /utf-8)
        endforeach()
    endif()
endif()

# CTest, built on its own (ctest -C Release): its test programs, and the code's own checks (tests/analysis.cmake) -
# the C++ formatted, and no more functions over lizard's complexity limits than tests/complexity.baseline (a ratchet:
# lowered when one is split)
if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    if(TARGET ooidget_core_tests)
        add_test(NAME ooidget_core_tests COMMAND ooidget_core_tests WORKING_DIRECTORY "$<TARGET_FILE_DIR:ooidget_core_tests>")
        add_test(NAME ooidget_c_tests COMMAND ooidget_c_tests WORKING_DIRECTORY "$<TARGET_FILE_DIR:ooidget_c_tests>")
    endif()
    if(TARGET ooidget_embed_c)   # (each example clicks the toggle: its state ends "on":true)
        add_test(NAME ooidget_embed_c COMMAND ooidget_embed_c "${CMAKE_CURRENT_SOURCE_DIR}/examples/embed/toggle.json" WORKING_DIRECTORY "$<TARGET_FILE_DIR:ooidget_embed_c>")
        set_tests_properties(ooidget_embed_c PROPERTIES PASS_REGULAR_EXPRESSION "\"on\":true" TIMEOUT 60)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_FOUND)
            add_test(NAME ooidget_embed_python COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/examples/embed/python/main.py" "$<TARGET_FILE:ooidget_c>")
            set_tests_properties(ooidget_embed_python PROPERTIES PASS_REGULAR_EXPRESSION "\"on\":true" TIMEOUT 60)
        endif()
    endif()
    foreach(check format complexity complexity-js)
        add_test(NAME ooidget_core_${check}_check COMMAND "${CMAKE_COMMAND}" "-DCHECK=${check}" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/analysis.cmake")
        set_tests_properties(ooidget_core_${check}_check PROPERTIES TIMEOUT 900)
    endforeach()
endif()
