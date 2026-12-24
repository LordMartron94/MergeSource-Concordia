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
    target_link_libraries(concordia_seal PRIVATE ${concordia_project_options} Concordia::Concordia)
    install(TARGETS concordia_seal RUNTIME DESTINATION bin)
endif()

if(BUILD_TESTING)
    add_executable(concordia_catalog_tests tests/c_catalog_tests.c)
    target_link_libraries(concordia_catalog_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_catalog_tests COMMAND concordia_catalog_tests)
    set_tests_properties(concordia_catalog_tests PROPERTIES TIMEOUT 120)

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

    if(TARGET concordia_seal)
        add_executable(concordia_list_packages_example examples/c_list_packages.c)
        target_link_libraries(concordia_list_packages_example PRIVATE ${concordia_project_options} Concordia::Concordia)

        add_executable(concordia_plan_packages_example examples/c_plan_packages.c)
        target_link_libraries(concordia_plan_packages_example PRIVATE ${concordia_project_options} Concordia::Concordia)

        add_test(NAME concordia_seal_tests COMMAND "${CMAKE_COMMAND}"
            "-DSEAL=$<TARGET_FILE:concordia_seal>"
            "-DLIST=$<TARGET_FILE:concordia_list_packages_example>"
            "-DPLAN=$<TARGET_FILE:concordia_plan_packages_example>"
            "-DWORK_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/seal-tests"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/c_seal_tests.cmake")
        set_tests_properties(concordia_seal_tests PROPERTIES TIMEOUT 120)
    endif()
endif()
