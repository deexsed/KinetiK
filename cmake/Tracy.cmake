include(FetchContent)

set(TRACY_ENABLE ON)
set(TRACY_ON_DEMAND ON)
set(TRACY_ONLY_LOCALHOST ON)
set(TRACY_NO_BROADCAST ON)
set(TRACY_NO_CODE_TRANSFER ON)

FetchContent_Declare(tracy
    GIT_REPOSITORY https://github.com/wolfpld/tracy.git
    GIT_TAG f2a4f2529e7e71844c9e434b877770a21ecf7587 # v0.15.0
    SYSTEM)
FetchContent_MakeAvailable(tracy)
