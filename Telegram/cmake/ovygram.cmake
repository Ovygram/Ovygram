set(OVYGRAM_PYTHON_ROOT "" CACHE PATH "Pinned Ovygram Python bundle")
option(OVYGRAM_SYSTEM_PYTHON "Link the system Python instead of the bundled one (Linux)." OFF)
# Native settings and menus also compile without the optional plugin runtime.
target_sources(Telegram PRIVATE
    SourceFiles/ovygram/i18n.cpp
    SourceFiles/ovygram/extra_features.cpp
)
if (NOT OVYGRAM_PYTHON_ROOT)
    return()
endif()

if (NOT (WIN32 OR LINUX) OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Ovygram Python requires Windows or Linux x64.")
endif()

if (OVYGRAM_SYSTEM_PYTHON AND NOT LINUX)
    message(FATAL_ERROR "OVYGRAM_SYSTEM_PYTHON is supported only on Linux.")
endif()

set(plugin_python ${OVYGRAM_PYTHON_ROOT})

target_sources(Telegram PRIVATE
    SourceFiles/dialogs/suggestions/suggestion_plugin_updates.cpp
    SourceFiles/api/api_plugins.cpp
    SourceFiles/api/api_plugins.h
    SourceFiles/core/plugin_runtime_bridge.cpp
    SourceFiles/core/plugin_runtime_api.h
    SourceFiles/core/plugin_runtime.h
    SourceFiles/ovygram/auto_update.cpp
    SourceFiles/ovygram/auto_update.h
    SourceFiles/ovygram/auto_update_verify.cpp
    SourceFiles/ovygram/auto_update_verify.h
    SourceFiles/ovygram/auto_update_view.cpp
    SourceFiles/ovygram/auto_update_view.h
    SourceFiles/ovygram/chat_bars.h
    SourceFiles/ovygram/chat_decorations.cpp
    SourceFiles/ovygram/chat_list_filter.cpp
    SourceFiles/ovygram/chat_list_filter.h
    SourceFiles/ovygram/chat_decorations.h
    SourceFiles/ovygram/cross_account_forward.cpp
    SourceFiles/ovygram/cross_account_forward.h
    SourceFiles/ovygram/forward_account_strip.cpp
    SourceFiles/ovygram/forward_account_strip.h
    SourceFiles/ovygram/i18n.h
    SourceFiles/ovygram/i18n_rpl.h
    SourceFiles/ovygram/message_decorations.cpp
    SourceFiles/ovygram/message_decorations.h
    SourceFiles/ovygram/plugin_commands.cpp
    SourceFiles/ovygram/plugin_commands.h
    SourceFiles/ovygram/plugin_elements.cpp
    SourceFiles/ovygram/plugin_elements.h
    SourceFiles/ovygram/plugin_install.cpp
    SourceFiles/ovygram/plugin_install.h
    SourceFiles/ovygram/plugin_install_view.cpp
    SourceFiles/ovygram/plugin_install_view.h
    SourceFiles/ovygram/plugin_list_view.cpp
    SourceFiles/ovygram/plugin_list_view.h
    SourceFiles/ovygram/plugin_management_view.cpp
    SourceFiles/ovygram/plugin_management_view.h
    SourceFiles/ovygram/plugin_ui_tree.cpp
    SourceFiles/ovygram/plugin_ui_tree.h
    SourceFiles/ovygram/plugin_updates.cpp
    SourceFiles/ovygram/plugin_updates.h
    SourceFiles/ovygram/plugin_trust_badge.h
    SourceFiles/ovygram/plugin_actions.cpp
    SourceFiles/ovygram/plugin_actions.h
    SourceFiles/ovygram/plugin_main_menu.cpp
    SourceFiles/ovygram/plugin_main_menu.h
    SourceFiles/ovygram/plugin_menus.cpp
    SourceFiles/ovygram/plugin_menus.h
    SourceFiles/ovygram/plugin_client_actions.h
    SourceFiles/ovygram/plugin_text.cpp
    SourceFiles/ovygram/plugin_text.h
    SourceFiles/ovygram/plugin_popup_menu.cpp
    SourceFiles/ovygram/plugin_popup_menu.h
    SourceFiles/ovygram/details_view.cpp
    SourceFiles/ovygram/details_view.h
    SourceFiles/ovygram/keywords.cpp
    SourceFiles/ovygram/forward_copy.cpp
    SourceFiles/ovygram/forward_copy.h
    SourceFiles/ovygram/feature_dialogs.h
    SourceFiles/ovygram/extra_features.h
    SourceFiles/ovygram/extra_features_view.cpp
    SourceFiles/ovygram/poll_results_cache.cpp
    SourceFiles/ovygram/poll_results_cache.h
    SourceFiles/settings/sections/settings_extra_features.cpp
    SourceFiles/settings/sections/settings_extra_features.h
    SourceFiles/ovygram/profile_registration_anchors.h
    SourceFiles/ovygram/stacked_drafts.cpp
    SourceFiles/ovygram/stacked_drafts.h
    SourceFiles/ovygram/stacked_drafts_view.cpp
    SourceFiles/ovygram/stacked_drafts_view.h
    SourceFiles/ovygram/media_metadata.cpp
    SourceFiles/ovygram/media_metadata.h
    SourceFiles/ovygram/message_info.cpp
    SourceFiles/ovygram/message_info.h
    SourceFiles/ovygram/plugin_panel_buttons.cpp
    SourceFiles/ovygram/plugin_panel_buttons.h
    SourceFiles/ovygram/plugin_native.cpp
    SourceFiles/ovygram/plugin_native.h
    SourceFiles/ovygram/plugin_paint.cpp
    SourceFiles/ovygram/plugin_paint.h
    SourceFiles/ovygram/plugin_section.cpp
    SourceFiles/ovygram/plugin_list_visibility.cpp
    SourceFiles/ovygram/plugin_list_visibility.h
    SourceFiles/ovygram/plugin_search.cpp
    SourceFiles/ovygram/plugin_search.h
    SourceFiles/ovygram/plugin_section.h
    SourceFiles/ovygram/plugin_media.cpp
    SourceFiles/ovygram/plugin_media.h
    SourceFiles/ovygram/plugin_proxy_view.cpp
    SourceFiles/ovygram/plugin_proxy_view.h
    SourceFiles/ovygram/plugin_ui.cpp
    SourceFiles/ovygram/plugin_widgets.cpp
    SourceFiles/ovygram/plugin_widgets.h
    SourceFiles/ovygram/protected_ui.cpp
    SourceFiles/ovygram/protected_ui.h
    SourceFiles/ovygram/telemetry.cpp
    SourceFiles/ovygram/telemetry.h
    SourceFiles/ovygram/telemetry_crash_marker.cpp
    SourceFiles/ovygram/telemetry_crash_marker.h
    SourceFiles/ovygram/telemetry_view.cpp
    SourceFiles/ovygram/telemetry_view.h
    SourceFiles/ovygram/plugin_ui.h
    SourceFiles/settings/sections/settings_plugins.cpp
    SourceFiles/settings/sections/settings_plugins.h
)
set(OVYGRAM_BUILD_COMMIT "" CACHE STRING "Optional git commit SHA embedded for auto-update checks")
target_compile_definitions(Telegram PRIVATE OVYGRAM_ENABLED)
if (OVYGRAM_BUILD_COMMIT)
    target_compile_definitions(Telegram PRIVATE OVYGRAM_BUILD_COMMIT=${OVYGRAM_BUILD_COMMIT})
endif()
target_link_libraries(Telegram PRIVATE ${CMAKE_DL_LIBS})

# Keep Telegram's system-only load policy for ordinary imports. The application
# loads this bridge from its private Python directory using an absolute path.
add_library(ovygram_host SHARED
    SourceFiles/core/plugin_runtime.cpp
    SourceFiles/core/plugin_runtime_exports.cpp
)
target_compile_features(ovygram_host PRIVATE cxx_std_20)
# The host shares class names with the bridge in Telegram, so on Linux only the
# C API may be exported, or the dynamic linker could bind them to each other.
set_target_properties(ovygram_host PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_include_directories(ovygram_host PRIVATE SourceFiles)
target_include_directories(ovygram_host SYSTEM PRIVATE
    "${plugin_python}/pybind11/include"
)

if (OVYGRAM_SYSTEM_PYTHON)
    find_package(Python3 3.13 REQUIRED COMPONENTS Development.Embed)
    target_compile_definitions(ovygram_host PRIVATE OVYGRAM_SYSTEM_PYTHON)
    target_link_libraries(ovygram_host PRIVATE Python3::Python)
else()
    if (WIN32)
        set(plugin_python_library python313.lib)
    else()
        set(plugin_python_library libpython3.13.so)
    endif()
    target_include_directories(ovygram_host SYSTEM PRIVATE
        "${plugin_python}/tools/include"
    )
    target_link_directories(ovygram_host PRIVATE "${plugin_python}/tools/libs")
    target_link_libraries(ovygram_host PRIVATE "${plugin_python}/tools/libs/${plugin_python_library}")

    if (WIN32)
        target_link_options(ovygram_host PRIVATE /DEPENDENTLOADFLAG:0)
    else()
        set_target_properties(ovygram_host PROPERTIES
            BUILD_WITH_INSTALL_RPATH ON
            INSTALL_RPATH "$ORIGIN")
    endif()
endif()

# Refresh the SDK even when Telegram itself does not relink. Cached Python
# bundles may contain registry.json from before the server was deployed.
# TARGET_FILE_DIR does not create a reverse dependency (CMP0112 NEW).
add_custom_target(ovygram_sdk
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/PluginSDK" "$<TARGET_FILE_DIR:Telegram>/python/sdk"
    VERBATIM
)
add_dependencies(Telegram ovygram_host ovygram_sdk)
if (WIN32)
    # Static Qt Network uses the Windows DNS API for lookups.
    target_link_libraries(Telegram PRIVATE dnsapi)

    add_executable(OvygramUpdater WIN32
        SourceFiles/_other/ovygram_updater_win.cpp
    )
    target_compile_features(OvygramUpdater PRIVATE cxx_std_20)
    target_compile_definitions(OvygramUpdater PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    set_target_properties(OvygramUpdater PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
    target_link_libraries(OvygramUpdater PRIVATE
        desktop-app::external_zlib
        bcrypt
        shell32
    )
    add_dependencies(Telegram OvygramUpdater)

    add_executable(OvygramUpdateVerifyTest EXCLUDE_FROM_ALL
        SourceFiles/ovygram/i18n.cpp
        SourceFiles/ovygram/auto_update_verify.cpp
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/ovygram/tests/auto_update_verify_driver.cpp"
    )
    target_compile_features(OvygramUpdateVerifyTest PRIVATE cxx_std_20)
    target_compile_options(OvygramUpdateVerifyTest PRIVATE
        /Zc:__cplusplus
        /permissive-
        /utf-8
        /EHsc
    )
    target_compile_definitions(OvygramUpdateVerifyTest PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        QT_CORE_LIB
        _SILENCE_STDEXT_ARR_ITERS_DEPRECATION_WARNING
    )
    target_include_directories(OvygramUpdateVerifyTest PRIVATE SourceFiles)
    target_include_directories(OvygramUpdateVerifyTest SYSTEM PRIVATE
        "${qt_loc}/include"
        "${qt_loc}/include/QtCore"
        "${qt_loc}/mkspecs/win32-msvc"
    )
    set_target_properties(OvygramUpdateVerifyTest PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
    target_link_libraries(OvygramUpdateVerifyTest PRIVATE
        "${qt_loc}/lib/Qt${QT_VERSION_MAJOR}Core$<$<CONFIG:Debug>:d>.lib"
        "${qt_loc}/lib/Qt${QT_VERSION_MAJOR}BundledPcre2$<$<CONFIG:Debug>:d>.lib"
        desktop-app::external_zlib
        desktop-app::external_openssl_crypto
        ws2_32
        crypt32
        bcrypt
        ncrypt
        secur32
        advapi32
        user32
        shell32
        ole32
        oleaut32
        uuid
        netapi32
        userenv
        version
        winmm
        mpr
        authz
        synchronization
        runtimeobject
        shlwapi
        psapi
        ntdll
    )
endif()
add_custom_command(TARGET Telegram POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${plugin_python}/python" "$<TARGET_FILE_DIR:Telegram>/python"
    # The bundle holds the SDK from the time it was staged; use the current one.
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/PluginSDK" "$<TARGET_FILE_DIR:Telegram>/python/sdk"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:ovygram_host>"
        "$<TARGET_FILE_DIR:Telegram>/python/$<TARGET_FILE_NAME:ovygram_host>"
    VERBATIM
)
