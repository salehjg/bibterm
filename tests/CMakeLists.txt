add_executable(unit_tests unit.cpp documents.cpp assistant.cpp migrate.cpp protocol.cpp citations.cpp tui.cpp move.cpp wipe.cpp)
target_compile_definitions(unit_tests PRIVATE BIBTERM_SOURCE="${PROJECT_SOURCE_DIR}")
add_executable(fake_server fake_server.cpp)
target_link_libraries(unit_tests PRIVATE bibterm_engine_lib bibterm_tui_lib doctest httplib)
target_link_libraries(fake_server PRIVATE bibterm_base httplib)

add_executable(lookup_test EXCLUDE_FROM_ALL lookup.cpp)  # not part of ctest, see there
target_link_libraries(lookup_test PRIVATE bibterm_engine_lib)
add_dependencies(lookup_test bibterm-pdf)
add_dependencies(unit_tests bibterm-pdf bibterm-engine)
# Beside bibterm-pdf, which the engine expects in its own folder.
set_target_properties(lookup_test unit_tests fake_server PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})

# The slow ones run on their own, so that ctest -j can run them at the same time.
set(slow "many clients*" "killed writers*" "damage is found*" "nothing is lost if others write*"
    "deleting everything that is killed*")
foreach(name IN LISTS slow)
    string(REGEX REPLACE "[ *]+" "_" test ${name})
    add_test(NAME ${test} COMMAND unit_tests "--test-case=${name}")
    list(APPEND tests ${test})
endforeach()
list(JOIN slow "," slow)
add_test(NAME everything_else COMMAND unit_tests "--test-case-exclude=${slow}")

foreach(mode local ssh socket)
    add_test(NAME cli_${mode} COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/cli.sh $<TARGET_FILE_DIR:bibterm> ${mode})
endforeach()
add_test(NAME backup COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/backup.sh $<TARGET_FILE_DIR:bibterm>)
add_test(NAME citations COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/citations.sh $<TARGET_FILE_DIR:bibterm>)
add_test(NAME ai COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/ai.sh $<TARGET_FILE_DIR:bibterm>)
add_test(NAME devices COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/devices.sh $<TARGET_FILE_DIR:bibterm>)
add_test(NAME remote COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/remote.sh $<TARGET_FILE_DIR:bibterm>)
set_tests_properties(${tests} cli_local cli_ssh cli_socket backup ai citations devices remote everything_else PROPERTIES TIMEOUT 120)
# These need an ssh server program on this machine.
set_tests_properties(cli_ssh cli_socket remote PROPERTIES SKIP_RETURN_CODE 77)
