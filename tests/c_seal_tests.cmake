# Seals a directory with concordia_seal, lists it, changes one byte and lists it
# again. Expects SEAL, LIST and WORK_DIRECTORY.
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

file(WRITE "${packages}/base/data.txt" "datA")
c_run(0 "^Package base was rejected: \"data.txt\" differs from its hash.\n$" "${LIST}" "${packages}" "${public_key}" base)

# A key that others can read is refused, and nothing is sealed with it.
file(CHMOD "${seed}" PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ)
c_run(1 "owned private regular file" "${SEAL}" "${packages}/base" "${seed}")
file(CHMOD "${seed}" PERMISSIONS OWNER_READ OWNER_WRITE)

file(WRITE "${seed}" "too short")
c_run(1 "owned private regular file" "${SEAL}" "${packages}/base" "${seed}")
