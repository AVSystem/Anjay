cmake_minimum_required(VERSION 3.16)
project(anjay-at-event-log C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_EXTENSIONS OFF)

find_package(anjay REQUIRED)

add_executable(${PROJECT_NAME}
               src/main.c
               src/event_log.c
               src/event_log.h)
target_compile_definitions(${PROJECT_NAME} PRIVATE AVS_LOG_WITH_INFO)
target_link_libraries(${PROJECT_NAME} PRIVATE anjay)
