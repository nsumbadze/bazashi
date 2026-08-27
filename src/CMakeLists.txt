# SPDX-License-Identifier: GPL-3.0-or-later
#
# Layering is enforced here, by what each target is allowed to link:
#
#   bazashi_core  -> Qt6::Core only. No GUI, no libpq, no sqlite.
#   bazashi_db    -> core + libpq. Never links bazashi_ui.
#   bazashi_app   -> core + db + sqlite (+ libsecret). No widgets.
#   bazashi_ui    -> core + app + Qt6::Widgets. Never links libpq.
#
# If a change needs one of these to link something else, the design is wrong.

add_subdirectory(core)
add_subdirectory(db)
add_subdirectory(app)
add_subdirectory(ui)

add_executable(bazashi main.cpp)
target_link_libraries(bazashi PRIVATE bazashi_ui bazashi_app bazashi_core bazashi_branding)
bazashi_set_warnings(bazashi)

set_target_properties(bazashi PROPERTIES
    OUTPUT_NAME "${BAZASHI_APP_NAME}"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

include(GNUInstallDirs)
install(TARGETS bazashi RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
