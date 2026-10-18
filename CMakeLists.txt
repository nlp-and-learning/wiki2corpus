cmake_minimum_required(VERSION 3.28)
project(wiki2corpus LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

set(WIKILIB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WIKILIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)

FetchContent_Declare(wikilib
    GIT_REPOSITORY https://github.com/nlp-and-learning/wikilib.git
    GIT_TAG v0.1.0-rc.2
)
FetchContent_MakeAvailable(wikilib)

add_executable(dumper src/main.cpp)
target_link_libraries(dumper PRIVATE wikilib::wikilib)
target_compile_definitions(dumper PRIVATE
    WIKI2CORPUS_DEFAULT_LANGUAGES="${CMAKE_CURRENT_SOURCE_DIR}/languages.txt")

find_package(PkgConfig REQUIRED)
pkg_check_modules(HUNSPELL REQUIRED IMPORTED_TARGET hunspell)
find_package(ICU REQUIRED COMPONENTS uc)

add_executable(wordfreq src/wordfreq.cpp)
target_link_libraries(wordfreq PRIVATE PkgConfig::HUNSPELL ICU::uc)
