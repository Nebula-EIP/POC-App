# Tests CMakeLists.txt

# Shared library fixtures loaded at runtime by the ModuleLoader tests.
add_subdirectory(core/modules/fixtures)

# Collect test files from core and render
file(GLOB_RECURSE TEST_SOURCES "core/**.cpp" "render/**.cpp")

# The module fixtures are shared libraries of their own, they must never be
# compiled into the test executable.
list(FILTER TEST_SOURCES EXCLUDE REGEX "/core/modules/fixtures/")

# Create test executable
if(TEST_SOURCES)
    add_executable(unit_tests ${TEST_SOURCES}
        editor/test_locale.cpp 
        editor/component_adapter_test.cpp
        editor/connection_request_test.cpp
        editor/configuration_test.cpp
        editor/graph_validation_test.cpp
        editor/link_drop_test.cpp
        editor/node_canvas_test.cpp
        editor/node_clipboard_test.cpp
        editor/node_picker_test.cpp
        editor/node_view_test.cpp
        editor/notification_stack_test.cpp
        editor/property_change_test.cpp
        editor/top_bar_test.cpp
        utils/palette_test.cpp
        modules/c/c_module_tests.cpp
        modules/c/c_renderer_test.cpp
        modules/c/nodes/c_node_list_capability_test.cpp
        modules/c/validation/c_validation_capability_test.cpp
        ${CMAKE_SOURCE_DIR}/modules/c/renderer/renderer.cpp
        ${CMAKE_SOURCE_DIR}/modules/c/nodes/c_node_list_capability.cpp
        ${CMAKE_SOURCE_DIR}/modules/c/validation/c_validation_capability.cpp
        ${CMAKE_SOURCE_DIR}/src/editor/ui/node_view.cpp
        ${CMAKE_SOURCE_DIR}/src/editor/ui/node_picker.cpp
        ${CMAKE_SOURCE_DIR}/src/editor/ui/link_drop.cpp
        ${CMAKE_SOURCE_DIR}/src/editor/ui/graph_validation.cpp
        ${CMAKE_SOURCE_DIR}/src/editor/ui/top_bar.cpp
        ${CMAKE_SOURCE_DIR}/src/editor/configuration.cpp
    )

    # Allow includes for core tests
    target_include_directories(unit_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src/core
        ${CMAKE_SOURCE_DIR}/modules/c
        ${CMAKE_SOURCE_DIR}/src/editor
    )

    # Link with project libraries when available
    target_link_libraries(unit_tests PRIVATE
        project_warnings
        gtest
        gtest_main
        gmock
        i18n
        neb_graph
        core_capabilities
        core_modules
        neb_render
        core_node_catalog
    )

    # For tests that want the real translations:
    target_compile_definitions(unit_tests PRIVATE
        NEBULA_LOCALES_DIR="${CMAKE_SOURCE_DIR}/locales"
    )

    # The loader tests open real shared libraries, so they need their absolute
    # paths. Generator expressions keep this correct for multi-config builds.
    target_compile_definitions(unit_tests PRIVATE
        NEBULA_FIXTURE_VALID="$<TARGET_FILE:fixture_valid_module>"
        NEBULA_FIXTURE_SECOND="$<TARGET_FILE:fixture_second_module>"
        NEBULA_FIXTURE_RENDERER="$<TARGET_FILE:fixture_renderer_module>"
        NEBULA_FIXTURE_NO_FACTORY="$<TARGET_FILE:fixture_no_factory_module>"
        NEBULA_FIXTURE_NULL_FACTORY="$<TARGET_FILE:fixture_null_factory_module>"
        NEBULA_FIXTURE_INIT_FAIL="$<TARGET_FILE:fixture_init_fail_module>"
        NEBULA_FIXTURE_NO_TYPES="$<TARGET_FILE:fixture_no_types_module>"
        NEBULA_FIXTURE_NO_NODES="$<TARGET_FILE:fixture_no_nodes_module>"
        NEBULA_FIXTURE_WRONG_ID="$<TARGET_FILE:fixture_wrong_id_module>"
    )

    # The palette tests read the palette file of the project.
    target_compile_definitions(unit_tests PRIVATE
        NEBULA_PALETTE_FILE="${CMAKE_SOURCE_DIR}/palette.yaml"
    )

    # The module needs to know where its shared library is.
    target_compile_definitions(unit_tests PRIVATE
        NEBULA_C_MODULE="$<TARGET_FILE:neb_c_module>"
    )

    # The fixtures must exist before the tests run (and before CTest discovers
    # them).
    add_dependencies(unit_tests ${NEBULA_FIXTURE_TARGETS})

    # Auto-discover all Google Test tests
    include(GoogleTest)
    gtest_discover_tests(unit_tests)
else()
    message(STATUS "No test files found - skipping test creation")
endif()
