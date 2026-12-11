include(FetchContent)

FetchContent_Declare(flatbuffers
    URL https://codeload.github.com/google/flatbuffers/tar.gz/7e163021e59cca4f8e1e35a7c828b5c6b7915953
    URL_HASH SHA256=4236c5d22309abeac2384d3800febcc8d60423e8cb2f573abfa8f798352c4536
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
block(SCOPE_FOR VARIABLES)
    set(FLATBUFFERS_BUILD_TESTS OFF)
    set(FLATBUFFERS_BUILD_FLATLIB OFF)
    set(FLATBUFFERS_BUILD_FLATC ON)
    set(FLATBUFFERS_INSTALL OFF)
    FetchContent_MakeAvailable(flatbuffers)
endblock()
