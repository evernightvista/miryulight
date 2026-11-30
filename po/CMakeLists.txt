find_program(MSGFMT_EXECUTABLE msgfmt)

if(MSGFMT_EXECUTABLE)
    file(GLOB PO_FILES RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/*.po")
    set(MO_FILES "")
    foreach(po ${PO_FILES})
        get_filename_component(lang "${po}" NAME_WE)
        set(mo "${CMAKE_CURRENT_BINARY_DIR}/${lang}.mo")
        add_custom_command(
            OUTPUT "${mo}"
            COMMAND ${MSGFMT_EXECUTABLE} -o "${mo}" "${CMAKE_CURRENT_SOURCE_DIR}/${po}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${po}"
            VERBATIM
        )
        install(FILES "${mo}"
                DESTINATION ${CMAKE_INSTALL_LOCALEDIR}/${lang}/LC_MESSAGES
                RENAME miryulight.mo)
        list(APPEND MO_FILES "${mo}")
        # Also expose the catalog in the build tree using the standard gettext
        # layout so the application is translated when run uninstalled (the
        # runtime probes <bindir>/locale among other locations).
        set(mo_in_tree "${CMAKE_BINARY_DIR}/locale/${lang}/LC_MESSAGES/miryulight.mo")
        add_custom_command(
            OUTPUT "${mo_in_tree}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/locale/${lang}/LC_MESSAGES"
            COMMAND ${CMAKE_COMMAND} -E copy "${mo}" "${mo_in_tree}"
            DEPENDS "${mo}"
            VERBATIM
        )
        list(APPEND MO_FILES "${mo_in_tree}")
    endforeach()
    add_custom_target(miryulight_translations ALL DEPENDS ${MO_FILES})
endif()
