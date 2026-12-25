# Seals a directory with concordia_seal, lists, plans and fixes it, changes one
# byte and lists it again. Also seals a package with a binary. Expects SEAL,
# LIST, PLAN, PROPOSE, PLUGIN and WORK_DIRECTORY.
set(seed "${WORK_DIRECTORY}/author.seed")
set(packages "${WORK_DIRECTORY}/packages")

file(REMOVE_RECURSE "${WORK_DIRECTORY}")
file(WRITE "${seed}" "0123456789abcdef0123456789abcdef")
file(CHMOD "${seed}" PERMISSIONS OWNER_READ OWNER_WRITE)
file(WRITE "${packages}/base/concordia.json"
    "{\"concordia\": 1, \"id\": \"base\", \"name\": \"Base\", \"version\": \"1.2.3\"}\n")
file(WRITE "${packages}/base/data.txt" "data")

function(c_run expected_status expected_text)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)

    if(NOT status STREQUAL "${expected_status}")
        message(FATAL_ERROR "${ARGN}: status ${status}, expected ${expected_status}\n${output}")
    endif()

    if(NOT output MATCHES "${expected_text}")
        message(FATAL_ERROR "${ARGN}: expected \"${expected_text}\" in\n${output}")
    endif()

    set(c_output "${output}" PARENT_SCOPE)
endfunction()

c_run(1 "Usage: concordia_seal" "${SEAL}")
c_run(0 "" "${SEAL}" --public-key "${seed}")
string(STRIP "${c_output}" public_key)

c_run(0 "Sealed " "${SEAL}" "${packages}/base" "${seed}")
c_run(0 "^base 1.2.3\n$" "${LIST}" "${packages}" "${public_key}" base)

set(plugins "${WORK_DIRECTORY}/plugins")
file(WRITE "${plugins}/base/concordia.json"
    "{\"concordia\": 1, \"id\": \"base\", \"name\": \"Base\", \"version\": \"1.0.0\", \"binary\": \"plugin.so\"}\n")
configure_file("${PLUGIN}" "${plugins}/base/plugin.so" COPYONLY)
c_run(0 "Sealed " "${SEAL}" "${plugins}/base" "${seed}")
file(READ "${plugins}/base/concordia.json" manifest)

if(NOT manifest MATCHES "\"interfaces\".*\"test.greeting\"")
    message(FATAL_ERROR "sealing recorded no interfaces:\n${manifest}")
endif()

c_run(0 "^base 1.0.0\n$" "${LIST}" "${plugins}" "${public_key}" base)

set(planned "${WORK_DIRECTORY}/planned")
file(WRITE "${planned}/base/concordia.json"
    "{\"concordia\": 1, \"id\": \"demo.base\", \"name\": \"Base\", \"version\": \"1.2.3\"}\n")
file(WRITE "${planned}/app/concordia.json"
    "{\"concordia\": 1, \"id\": \"demo.app\", \"name\": \"App\", \"version\": \"1.0.0\", \"requires\": [{\"id\": \"demo.base\"}]}\n")
file(WRITE "${planned}/lost/concordia.json"
    "{\"concordia\": 1, \"id\": \"demo.lost\", \"name\": \"Lost\", \"version\": \"1.0.0\", \"requires\": [{\"id\": \"demo.gone\"}]}\n")

foreach(name base app lost)
    c_run(0 "Sealed " "${SEAL}" "${planned}/${name}" "${seed}")
endforeach()

c_run(0 "^demo.base 1.2.3\ndemo.app 1.0.0\nPackage demo.lost requires demo.gone, which is missing.\n$"
    "${PLAN}" "${planned}" "${public_key}" "demo.*" demo.app demo.base demo.lost)

# The broken set is fixed by one proposal, whose changes come first.
c_run(0 "^Enable package demo\\.base at version 1\\.2\\.3\\.\ndemo.base 1.2.3\ndemo.app 1.0.0\n$"
    "${PROPOSE}" "${planned}" "${public_key}" "demo.*" demo.app)
c_run(1 "^Package demo.lost requires demo.gone, which is missing.\n$" "${PROPOSE}" "${planned}" "${public_key}" "demo.*" demo.lost)

file(WRITE "${packages}/base/data.txt" "datA")
c_run(0 "^Package base was rejected: \"data.txt\" differs from its hash.\n$" "${LIST}" "${packages}" "${public_key}" base)

# A key that others can read is refused, and nothing is sealed with it.
file(CHMOD "${seed}" PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ)
c_run(1 "owned private regular file" "${SEAL}" "${packages}/base" "${seed}")
file(CHMOD "${seed}" PERMISSIONS OWNER_READ OWNER_WRITE)

file(WRITE "${seed}" "too short")
c_run(1 "owned private regular file" "${SEAL}" "${packages}/base" "${seed}")
