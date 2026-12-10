cmake_minimum_required(VERSION 3.12)

if(NOT DEFINED RETROFE_VERSION_SOURCE_DIR)
    get_filename_component(RETROFE_VERSION_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../Source" ABSOLUTE)
endif()
if(NOT DEFINED RETROFE_VERSION_BINARY_DIR)
    set(RETROFE_VERSION_BINARY_DIR "${CMAKE_BINARY_DIR}")
endif()

set(GIT_COMMIT_NO "0")
set(GIT_SHORT_HASH "0")
set(RETROFE_WC_BRANCH "Outside Git")
set(RETROFE_GIT_DIRTY "0")
set(version_has_git FALSE)
find_package(Git QUIET)
if(GIT_FOUND)
    set(git_command "${GIT_EXECUTABLE}")
    # MSBuild drops empty environment values. Preserve Git's ordered runtime
    # config as -c arguments, including explicit empty values, instead of
    # passing a broken GIT_CONFIG_COUNT/KEY/VALUE environment to Git.
    if(DEFINED ENV{GIT_CONFIG_COUNT} AND "$ENV{GIT_CONFIG_COUNT}" MATCHES "^[0-9]+$"
            AND "$ENV{GIT_CONFIG_COUNT}" GREATER 0)
        set(runtime_config)
        set(config_complete TRUE)
        math(EXPR last_config "$ENV{GIT_CONFIG_COUNT} - 1")
        foreach(index RANGE 0 ${last_config})
            if(NOT DEFINED ENV{GIT_CONFIG_KEY_${index}})
                set(config_complete FALSE)
                break()
            endif()
            set(key "$ENV{GIT_CONFIG_KEY_${index}}")
            set(value "$ENV{GIT_CONFIG_VALUE_${index}}")
            string(REPLACE ";" "\;" argument "${key}=${value}")
            list(APPEND runtime_config -c "${argument}")
        endforeach()
        if(config_complete)
            set(git_command "${CMAKE_COMMAND}" -E env GIT_CONFIG_COUNT=0
                "${GIT_EXECUTABLE}" ${runtime_config})
        endif()
    endif()
    # Retry parents when a tool has left a non-repository .git directory below
    # the real checkout. Leave that metadata untouched.
    get_filename_component(git_working_dir "${RETROFE_VERSION_SOURCE_DIR}" ABSOLUTE)
    while(TRUE)
        execute_process(COMMAND ${git_command} rev-parse --show-toplevel
            WORKING_DIRECTORY "${git_working_dir}" RESULT_VARIABLE repository_result
            OUTPUT_QUIET ERROR_QUIET)
        if(repository_result EQUAL 0)
            break()
        endif()
        get_filename_component(parent "${git_working_dir}" DIRECTORY)
        if(parent STREQUAL git_working_dir)
            set(git_working_dir "")
            break()
        endif()
        set(git_working_dir "${parent}")
    endwhile()
    if(git_working_dir)
        execute_process(COMMAND ${git_command} rev-list --count HEAD
            WORKING_DIRECTORY "${git_working_dir}" RESULT_VARIABLE count_result
            OUTPUT_VARIABLE commit_count OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        execute_process(COMMAND ${git_command} rev-parse --short HEAD
            WORKING_DIRECTORY "${git_working_dir}" RESULT_VARIABLE hash_result
            OUTPUT_VARIABLE short_hash OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        execute_process(COMMAND ${git_command} rev-parse --abbrev-ref HEAD
            WORKING_DIRECTORY "${git_working_dir}" RESULT_VARIABLE branch_result
            OUTPUT_VARIABLE branch OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        execute_process(COMMAND ${git_command} status --porcelain --untracked-files=normal
            WORKING_DIRECTORY "${git_working_dir}" RESULT_VARIABLE status_result
            OUTPUT_VARIABLE worktree_status OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(count_result EQUAL 0 AND hash_result EQUAL 0 AND branch_result EQUAL 0 AND status_result EQUAL 0)
            set(version_has_git TRUE)
            set(GIT_COMMIT_NO "${commit_count}")
            set(GIT_SHORT_HASH "${short_hash}")
            set(RETROFE_WC_BRANCH "${branch}")
            if(NOT worktree_status STREQUAL "")
                set(RETROFE_GIT_DIRTY "1")
            endif()
        endif()
    endif()
endif()

# CMake honors SOURCE_DATE_EPOCH for reproducible builds.
string(TIMESTAMP RETROFE_BUILD_DATE "%Y-%m-%dT%H:%M:%SZ" UTC)
set(RETROFE_VERSION_MAJOR "2504")
set(RETROFE_VERSION_MINOR "2")
set(RETROFE_VERSION_PATCH "${GIT_SHORT_HASH}")
set(RETROFE_VERSION_GITNO "${GIT_COMMIT_NO}")
set(RETROFE_VERSION_DESCRIBE "${RETROFE_VERSION_MAJOR}.${RETROFE_VERSION_MINOR}")
set(RETROFE_VERSION_LABEL "${RETROFE_VERSION_DESCRIBE}")
if(version_has_git)
    if(RETROFE_WC_BRANCH STREQUAL "master")
        set(RETROFE_WC_BRANCH "")
    elseif(RETROFE_WC_BRANCH STREQUAL "HEAD")
        set(RETROFE_WC_BRANCH "detached")
    endif()
    if(NOT RETROFE_WC_BRANCH STREQUAL "")
        string(APPEND RETROFE_VERSION_LABEL "-${RETROFE_WC_BRANCH}")
    endif()
    string(APPEND RETROFE_VERSION_LABEL "-${GIT_SHORT_HASH}")
    if(RETROFE_GIT_DIRTY)
        string(APPEND RETROFE_VERSION_LABEL "-dirty")
    endif()
else()
    string(APPEND RETROFE_VERSION_LABEL "-source")
endif()

file(MAKE_DIRECTORY "${RETROFE_VERSION_BINARY_DIR}/autogen")
set(header "// Auto-generated versioning header\n#ifndef VERSIONING_H\n#define VERSIONING_H\n\n")
foreach(name IN ITEMS RETROFE_VERSION_MAJOR RETROFE_VERSION_MINOR RETROFE_VERSION_PATCH
        RETROFE_VERSION_GITNO RETROFE_VERSION_DESCRIBE RETROFE_WC_BRANCH
        RETROFE_VERSION_LABEL RETROFE_GIT_DIRTY RETROFE_BUILD_DATE)
    set(value "${${name}}")
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    string(APPEND header "#define ${name} \"${value}\"\n")
endforeach()
string(APPEND header "\n#endif // VERSIONING_H\n")
file(WRITE "${RETROFE_VERSION_BINARY_DIR}/autogen/versioning.h" "${header}")
