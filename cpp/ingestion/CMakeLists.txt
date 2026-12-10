cmake_minimum_required(VERSION 3.16)
project(semantic_ingestion LANGUAGES CXX)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

include(FetchContent)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
FetchContent_MakeAvailable(nlohmann_json)
find_package(Threads REQUIRED)

set(INGESTION_SANITIZE "" CACHE STRING "Sanitizer for all targets: thread, address, or empty")
if(INGESTION_SANITIZE)
    add_compile_options(-fsanitize=${INGESTION_SANITIZE} -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${INGESTION_SANITIZE})
endif()

set(INGESTION_WARNINGS -Wall -Wextra -Wpedantic -Wconversion -Wshadow)

add_library(ingestion ingestion.cpp pipeline.cpp detail/clean.cpp)
target_compile_features(ingestion PUBLIC cxx_std_20)
target_include_directories(ingestion PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ingestion PUBLIC Threads::Threads PRIVATE nlohmann_json::nlohmann_json)
target_compile_options(ingestion PRIVATE ${INGESTION_WARNINGS})

add_executable(clean_posts tools/clean_posts.cpp)
target_link_libraries(clean_posts PRIVATE ingestion nlohmann_json::nlohmann_json)
target_compile_options(clean_posts PRIVATE ${INGESTION_WARNINGS})

enable_testing()
foreach(test clean_test bounded_queue_test ingestion_test)
    add_executable(${test} tests/${test}.cpp)
    target_link_libraries(${test} PRIVATE ingestion nlohmann_json::nlohmann_json)
    target_compile_options(${test} PRIVATE ${INGESTION_WARNINGS})
    add_test(NAME ${test} COMMAND ${test})
endforeach()

if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(ingestion_measure bench/measure.cpp)
    target_link_libraries(ingestion_measure PRIVATE ingestion)
    target_compile_options(ingestion_measure PRIVATE ${INGESTION_WARNINGS})
endif()
