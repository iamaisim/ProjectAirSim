# Feed an llvm-ar MRI script without requiring a Unix shell on a Windows host.
if(NOT DEFINED ARCHIVER OR NOT DEFINED MRI_SCRIPT)
    message(FATAL_ERROR "ARCHIVER and MRI_SCRIPT are required")
endif()

execute_process(
    COMMAND "${ARCHIVER}" -M
    INPUT_FILE "${MRI_SCRIPT}"
    RESULT_VARIABLE archive_result
    OUTPUT_VARIABLE archive_output
    ERROR_VARIABLE archive_error
)
if(NOT archive_result EQUAL 0)
    message(FATAL_ERROR "Static archive merge failed (${archive_result}): ${archive_output}${archive_error}")
endif()
