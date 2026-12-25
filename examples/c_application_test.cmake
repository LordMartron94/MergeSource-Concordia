# Runs the example application in an empty directory.
file(REMOVE_RECURSE "${WORK_DIRECTORY}")
file(MAKE_DIRECTORY "${WORK_DIRECTORY}")

execute_process(
    COMMAND "${APPLICATION}" "${MAGIC}" "${FIRE}"
    WORKING_DIRECTORY "${WORK_DIRECTORY}"
    RESULT_VARIABLE result
)

if(NOT result EQUAL 0)
    message(FATAL_ERROR "the example application failed: ${result}")
endif()
