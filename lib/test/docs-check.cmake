# ctest operations-doc: regenerate docs/operations.md and compare.
execute_process(COMMAND ${CLI} --markdown ${SRC}/include/biblo/biblo.h
                OUTPUT_FILE ${OUT} RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "biblo-cli --markdown failed")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files ${OUT} ${SRC}/docs/operations.md RESULT_VARIABLE diff)
if(NOT diff EQUAL 0)
    message(FATAL_ERROR "docs/operations.md is out of date: biblo-cli --markdown include/biblo/biblo.h > docs/operations.md")
endif()
