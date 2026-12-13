# Initial cache for the two Linux Docker builds. Never share compiled objects
# between Release and the instrumented configuration.
foreach(name IN ITEMS blake3 entt flatbuffers jolt kinetik_lz4 kinetik_sqlite kinetik_zstd nlohmann_json)
    string(TOUPPER "${name}" key)
    set(release_source "/src/build/linux-server-release/_deps/${name}-src")
    if(IS_DIRECTORY "/deps/${name}")
        set(FETCHCONTENT_SOURCE_DIR_${key} "/deps/${name}" CACHE PATH "Trusted BuildKit source")
    elseif(IS_DIRECTORY "${release_source}")
        set(FETCHCONTENT_SOURCE_DIR_${key} "${release_source}" CACHE PATH "Reuse verified Release source")
    endif()
endforeach()
