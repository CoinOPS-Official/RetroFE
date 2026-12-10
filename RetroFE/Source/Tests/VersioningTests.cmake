cmake_minimum_required(VERSION 3.24)
find_package(Git QUIET)
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef run_id)
set(fixture "${VERSION_TEST_DIR}/${run_id}")
set(repo "${fixture}/repo")
set(output "${fixture}/output")
file(MAKE_DIRECTORY "${repo}/Source")

function(git)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${repo}"
        -c user.name=RetroFEVersionTest -c user.email=version-test@example.invalid
        -c commit.gpgsign=false -c core.autocrlf=false ${ARGN}
        RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Fixture Git command failed: ${error}")
    endif()
endfunction()

function(generate epoch)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "SOURCE_DATE_EPOCH=${epoch}"
        "${CMAKE_COMMAND}" "-DRETROFE_VERSION_SOURCE_DIR=${repo}/Source"
        "-DRETROFE_VERSION_BINARY_DIR=${output}" ${ARGN} -P "${VERSION_SCRIPT}"
        RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Version generation failed: ${error}")
    endif()
endfunction()

function(expect name value)
    file(READ "${output}/autogen/versioning.h" header)
    string(FIND "${header}" "#define ${name} \"${value}\"" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "Expected ${name}=${value}:\n${header}")
    endif()
endfunction()

if(NOT GIT_FOUND)
    generate(0 -DCMAKE_DISABLE_FIND_PACKAGE_Git=TRUE)
    expect(RETROFE_VERSION_LABEL "2504.2-source")
    expect(RETROFE_BUILD_DATE "1970-01-01T00:00:00Z")
    message(STATUS "Source-archive version fallback passed; Git fixtures unavailable")
    return()
endif()

git(init)
git(symbolic-ref HEAD refs/heads/version-test)
file(WRITE "${repo}/Source/main.cpp" "int main() { return 0; }\n")
git(add Source/main.cpp)
git(commit -m baseline)
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${repo}" rev-parse --short HEAD
    OUTPUT_VARIABLE first_hash OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
# Exercise discovery in the presence of nested, non-repository tool metadata.
file(MAKE_DIRECTORY "${repo}/Source/.git")
file(WRITE "${repo}/Source/.git/ms-persist.xml" "<tool-metadata/>\n")
generate(0)
expect(RETROFE_VERSION_LABEL "2504.2-version-test-${first_hash}")
expect(RETROFE_GIT_DIRTY "0")
expect(RETROFE_BUILD_DATE "1970-01-01T00:00:00Z")

# MSBuild omits empty inherited values while retaining GIT_CONFIG_COUNT/KEY.
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    --unset=GIT_CONFIG_VALUE_0 GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=safe.directory
    "${CMAKE_COMMAND}" "-DGIT_EXECUTABLE=${GIT_EXECUTABLE}"
    "-DRETROFE_VERSION_SOURCE_DIR=${repo}/Source"
    "-DRETROFE_VERSION_BINARY_DIR=${output}" -P "${VERSION_SCRIPT}"
    RESULT_VARIABLE missing_value_result ERROR_VARIABLE missing_value_error)
if(NOT missing_value_result EQUAL 0)
    message(FATAL_ERROR "Dropped empty Git config regression: ${missing_value_error}")
endif()
expect(RETROFE_VERSION_LABEL "2504.2-version-test-${first_hash}")

file(APPEND "${repo}/Source/main.cpp" "// tracked modification\n")
generate(1)
expect(RETROFE_VERSION_LABEL "2504.2-version-test-${first_hash}-dirty")
expect(RETROFE_GIT_DIRTY "1")
expect(RETROFE_BUILD_DATE "1970-01-01T00:00:01Z")

git(checkout -- Source/main.cpp)
file(WRITE "${repo}/Source/new.cpp" "// untracked source\n")
generate(2)
expect(RETROFE_GIT_DIRTY "1")
git(add Source/new.cpp)
git(commit -m next-revision)
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${repo}" rev-parse --short HEAD
    OUTPUT_VARIABLE next_hash OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
generate(3)
expect(RETROFE_VERSION_LABEL "2504.2-version-test-${next_hash}")
expect(RETROFE_VERSION_GITNO "2")
expect(RETROFE_GIT_DIRTY "0")

git(checkout --detach HEAD)
generate(4)
expect(RETROFE_VERSION_LABEL "2504.2-detached-${next_hash}")
generate(5 -DCMAKE_DISABLE_FIND_PACKAGE_Git=TRUE)
expect(RETROFE_VERSION_LABEL "2504.2-source")
expect(RETROFE_GIT_DIRTY "0")
message(STATUS "Version labels: nested metadata, clean/dirty/untracked, new HEAD, detached HEAD, no Git and timestamp refresh passed")
