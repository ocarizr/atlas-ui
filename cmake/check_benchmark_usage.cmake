# A rejected command must report usage without starting a measurement or printing data.
execute_process(COMMAND "${program}" --invalid
    RESULT_VARIABLE status OUTPUT_VARIABLE report ERROR_VARIABLE diagnostic)
if(NOT status STREQUAL expected_status OR NOT report STREQUAL "" OR NOT diagnostic MATCHES "^usage: ")
    message(FATAL_ERROR "Expected usage and status ${expected_status}, got ${status}: ${diagnostic}${report}")
endif()
