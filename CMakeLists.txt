set(concordia_project_options)
if(TARGET MergeSource::Options)
    set(concordia_project_options MergeSource::Options)
endif()

file(GLOB concordia_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
)

add_library(concordia SHARED ${concordia_sources})
add_library(Concordia::Concordia ALIAS concordia)

target_include_directories(concordia PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(concordia
    PRIVATE ${concordia_project_options}
    PUBLIC Nexus::Nexus Proteus::Proteus Ordo::Ordo
)

option(CONCORDIA_BUILD_TOOLS "Build Concordia utilities" ON)

if(CONCORDIA_BUILD_TOOLS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(concordia_seal tools/c_seal.c)
    target_link_libraries(concordia_seal PRIVATE ${concordia_project_options} Concordia::Concordia Echo::Echo)
    install(TARGETS concordia_seal RUNTIME DESTINATION bin)
endif()

if(BUILD_TESTING)
    add_executable(concordia_catalog_tests tests/c_catalog_tests.c)
    target_link_libraries(concordia_catalog_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_catalog_tests COMMAND concordia_catalog_tests)
    set_tests_properties(concordia_catalog_tests PROPERTIES TIMEOUT 120)

    add_executable(concordia_local_tests tests/c_local_tests.c)
    target_link_libraries(concordia_local_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_local_tests COMMAND concordia_local_tests)
    set_tests_properties(concordia_local_tests PROPERTIES TIMEOUT 120)

    add_executable(concordia_issue_tests tests/c_issue_tests.c)
    target_link_libraries(concordia_issue_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_issue_tests COMMAND concordia_issue_tests)
    set_tests_properties(concordia_issue_tests PROPERTIES TIMEOUT 120)

    add_executable(concordia_profile_tests tests/c_profile_tests.c)
    target_link_libraries(concordia_profile_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_profile_tests COMMAND concordia_profile_tests)
    set_tests_properties(concordia_profile_tests PROPERTIES TIMEOUT 120)

    add_executable(concordia_plan_tests tests/c_plan_tests.c)
    target_link_libraries(concordia_plan_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_plan_tests COMMAND concordia_plan_tests)
    set_tests_properties(concordia_plan_tests PROPERTIES TIMEOUT 120)

    add_executable(concordia_data_tests tests/c_data_tests.c)
    target_link_libraries(concordia_data_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_data_tests COMMAND concordia_data_tests)
    set_tests_properties(concordia_data_tests PROPERTIES TIMEOUT 120)

    add_executable(concordia_proposal_tests tests/c_proposal_tests.c)
    target_link_libraries(concordia_proposal_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_proposal_tests COMMAND concordia_proposal_tests)
    set_tests_properties(concordia_proposal_tests PROPERTIES TIMEOUT 120)

    add_executable(concordia_session_tests tests/c_session_tests.c)
    target_link_libraries(concordia_session_tests PRIVATE ${concordia_project_options} Concordia::Concordia Echo::Echo)
    # The plugins the session tests start: one source, built once for each name.
    function(concordia_add_test_plugin name build)
        add_library(concordia_test_${name} SHARED tests/c_session_plugin.c)
        target_link_libraries(concordia_test_${name} PRIVATE ${concordia_project_options} Proteus::PluginAPI)
        set_target_properties(concordia_test_${name} PROPERTIES C_VISIBILITY_PRESET hidden)
        target_compile_definitions(concordia_test_${name} PRIVATE
            C_PLUGIN_IDENTIFIER="${name}" C_PLUGIN_BUILD=${build} ${ARGN})
        add_dependencies(concordia_session_tests concordia_test_${name})
        string(TOUPPER "${name}" upper)
        target_compile_definitions(concordia_session_tests PRIVATE
            C_TEST_PLUGIN_${upper}="$<TARGET_FILE:concordia_test_${name}>")
    endfunction()

    concordia_add_test_plugin(base 1 C_PLUGIN_GREETS)
    concordia_add_test_plugin(other 2 C_PLUGIN_GREETS)
    concordia_add_test_plugin(app 0 C_PLUGIN_ASKS)
    concordia_add_test_plugin(failing 3 C_PLUGIN_GREETS C_PLUGIN_FAILS)
    concordia_add_test_plugin(crashing 4 C_PLUGIN_GREETS C_PLUGIN_CRASHES)
    concordia_add_test_plugin(reader 0 C_PLUGIN_READS)
    concordia_add_test_plugin(owner 1 C_PLUGIN_OWNS)
    concordia_add_test_plugin(rival 7 C_PLUGIN_OWNS)
    concordia_add_test_plugin(first 2 C_PLUGIN_HOOKS)
    concordia_add_test_plugin(second 3 C_PLUGIN_HOOKS)
    concordia_add_test_plugin(replacer 4 C_PLUGIN_HOOKS C_PLUGIN_REPLACES)
    concordia_add_test_plugin(usurper 5 C_PLUGIN_HOOKS C_PLUGIN_REPLACES)
    concordia_add_test_plugin(broken 6 C_PLUGIN_HOOKS C_PLUGIN_REPLACES C_PLUGIN_FAILS)
    concordia_add_test_plugin(fallen 8 C_PLUGIN_OWNS C_PLUGIN_FAILS)
    concordia_add_test_plugin(proxy 9 C_PLUGIN_PROXIES)
    concordia_add_test_plugin(stuck 1 C_PLUGIN_STICKS)

    # The plugins' constructors call into the test program.
    set_target_properties(concordia_session_tests PROPERTIES ENABLE_EXPORTS ON)

    add_test(NAME concordia_session_tests COMMAND concordia_session_tests)
    set_tests_properties(concordia_session_tests PROPERTIES TIMEOUT 120)

    if(TARGET concordia_seal)
        add_executable(concordia_list_packages_example examples/c_list_packages.c)
        target_link_libraries(concordia_list_packages_example PRIVATE ${concordia_project_options} Concordia::Concordia)

        add_executable(concordia_plan_packages_example examples/c_plan_packages.c)
        target_link_libraries(concordia_plan_packages_example PRIVATE ${concordia_project_options} Concordia::Concordia)

        add_executable(concordia_propose_packages_example examples/c_propose_packages.c)
        target_link_libraries(concordia_propose_packages_example PRIVATE ${concordia_project_options} Concordia::Concordia)

        # The example application and its two plugins, run as a test of their own.
        add_executable(concordia_application_example examples/c_application.c)
        target_link_libraries(concordia_application_example PRIVATE ${concordia_project_options} Concordia::Concordia Echo::Echo)

        foreach(plugin magic fire)
            add_library(concordia_example_${plugin} SHARED examples/c_${plugin}_plugin.c)
            target_include_directories(concordia_example_${plugin} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
            target_link_libraries(concordia_example_${plugin} PRIVATE ${concordia_project_options} Nexus::Nexus Proteus::PluginAPI)
            set_target_properties(concordia_example_${plugin} PROPERTIES C_VISIBILITY_PRESET hidden)
            add_dependencies(concordia_application_example concordia_example_${plugin})
        endforeach()

        add_test(NAME concordia_application_example_tests COMMAND "${CMAKE_COMMAND}"
            "-DAPPLICATION=$<TARGET_FILE:concordia_application_example>"
            "-DMAGIC=$<TARGET_FILE:concordia_example_magic>"
            "-DFIRE=$<TARGET_FILE:concordia_example_fire>"
            "-DWORK_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/application-example"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/examples/c_application_test.cmake")
        set_tests_properties(concordia_application_example_tests PROPERTIES TIMEOUT 120)

        add_test(NAME concordia_seal_tests COMMAND "${CMAKE_COMMAND}"
            "-DSEAL=$<TARGET_FILE:concordia_seal>"
            "-DLIST=$<TARGET_FILE:concordia_list_packages_example>"
            "-DPLAN=$<TARGET_FILE:concordia_plan_packages_example>"
            "-DPROPOSE=$<TARGET_FILE:concordia_propose_packages_example>"
            "-DPLUGIN=$<TARGET_FILE:concordia_test_base>"
            "-DWORK_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/seal-tests"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/c_seal_tests.cmake")
        set_tests_properties(concordia_seal_tests PROPERTIES TIMEOUT 120)
    endif()
endif()
