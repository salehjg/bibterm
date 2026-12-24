add_executable(unit_tests unit.cpp)
target_link_libraries(unit_tests PRIVATE bibterm_engine_lib bibterm_client doctest)

# The slow ones run on their own, so that ctest -j can run them at the same time.
set(slow "many clients*" "killed writers*" "damage is found*")
foreach(name IN LISTS slow)
    string(REGEX REPLACE "[ *]+" "_" test ${name})
    add_test(NAME ${test} COMMAND unit_tests "--test-case=${name}")
endforeach()
list(JOIN slow "," slow)
add_test(NAME everything_else COMMAND unit_tests "--test-case-exclude=${slow}")
add_test(NAME cli COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/cli.sh $<TARGET_FILE_DIR:bibterm>)
