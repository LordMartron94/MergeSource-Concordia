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

if(BUILD_TESTING)
    add_executable(concordia_catalog_tests tests/c_catalog_tests.c)
    target_link_libraries(concordia_catalog_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_catalog_tests COMMAND concordia_catalog_tests)
    set_tests_properties(concordia_catalog_tests PROPERTIES TIMEOUT 120)

    add_executable(concordia_issue_tests tests/c_issue_tests.c)
    target_link_libraries(concordia_issue_tests PRIVATE ${concordia_project_options} Concordia::Concordia)
    add_test(NAME concordia_issue_tests COMMAND concordia_issue_tests)
    set_tests_properties(concordia_issue_tests PROPERTIES TIMEOUT 120)
endif()
