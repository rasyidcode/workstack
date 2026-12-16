cmake_minimum_required(VERSION 3.20)
project(vma_todo C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MONGOC REQUIRED IMPORTED_TARGET libmongoc-1.0)

add_executable(vma-todo
    src/main.c
    src/store.c
    src/import.c
    src/ui.c
)
target_include_directories(vma-todo PRIVATE src)
target_link_libraries(vma-todo PRIVATE PkgConfig::MONGOC)
target_compile_options(vma-todo PRIVATE -Wall -Wextra -Wpedantic -Werror)

install(TARGETS vma-todo RUNTIME DESTINATION bin)
