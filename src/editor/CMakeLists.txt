add_library(i18n STATIC i18n/translator.cpp)
target_include_directories(i18n PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(i18n PRIVATE project_warnings)

add_executable(Nebula
    main.cpp
    application.cpp
    configuration.cpp
    ui/connection_request.cpp
    ui/node_view.cpp
    ui/node_canvas.cpp
    ui/node_clipboard.cpp
    ui/notification_stack.cpp
    ui/top_bar.cpp
    ui/context_menu.cpp
    ui/node_picker.cpp
    ui/link_drop.cpp
    ui/graph_validation.cpp
    actions/action.cpp
    actions/action_manager.cpp
    project/nebula_file.cpp
    project/file_dialogs.cpp
)

target_include_directories(Nebula PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(Nebula PRIVATE
    i18n
    neb_graph
    core_modules
    core_node_catalog
    utils
    raylib
    project_warnings
    neb_render
    nlohmann_json::nlohmann_json
    portable_file_dialogs
)

add_custom_command(TARGET Nebula POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/locales
            $<TARGET_FILE_DIR:Nebula>/locales
)