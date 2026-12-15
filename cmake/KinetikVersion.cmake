# Version for development builds and source distributions without Git metadata.
set(KINETIK_VERSION "0.15.0-preview.1")

set(kinetik_git_root "${CMAKE_CURRENT_LIST_DIR}/..")
if(EXISTS "${kinetik_git_root}/.git")
    find_package(Git QUIET)
    if(Git_FOUND)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" describe --exact-match --match "v[0-9]*" HEAD
            WORKING_DIRECTORY "${kinetik_git_root}"
            RESULT_VARIABLE kinetik_describe_result
            OUTPUT_VARIABLE kinetik_tag
            ERROR_QUIET
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(kinetik_describe_result EQUAL 0 AND
           kinetik_tag MATCHES "^v((0|[1-9][0-9]*)[.](0|[1-9][0-9]*)[.](0|[1-9][0-9]*)([-+][0-9A-Za-z.+-]+)?)$")
            set(KINETIK_VERSION "${CMAKE_MATCH_1}")
        endif()
    endif()
endif()

string(REGEX MATCH "^[0-9]+[.][0-9]+[.][0-9]+" KINETIK_VERSION_NUMBER "${KINETIK_VERSION}")
