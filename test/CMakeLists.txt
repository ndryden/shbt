set(TEST_SOURCES
  no_error.c
  segfault.c
  ill.c
  intdiv.c
  intdiv2.c
  intdiv3.c
  bus.c
  wait.c
  demangle.c
  signal_registration.c
  test_exception.cpp
  )

foreach(src ${TEST_SOURCES})
  get_filename_component(_test_bin_name "${src}" NAME_WE)
  add_executable(${_test_bin_name} ${src})
  target_link_libraries(${_test_bin_name} PRIVATE shbt)
endforeach()

add_test(NAME no_error COMMAND no_error)

add_test(NAME demangle COMMAND demangle _Z4testv)
set_tests_properties(demangle PROPERTIES
  PASS_REGULAR_EXPRESSION "Demangling result: test\\(\\)")

add_test(NAME signal_registration COMMAND signal_registration)

add_executable(signal_errno_preserved
  signal_errno_preserved.c
  ../src/shbt_signal.c
  ../src/shbt_utils.c)
target_include_directories(signal_errno_preserved PRIVATE
  "${CMAKE_BINARY_DIR}"
  "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(signal_errno_preserved PRIVATE Threads::Threads)
add_test(NAME signal_errno_preserved COMMAND signal_errno_preserved)

if (SHBT_SANITIZER STREQUAL "undefined")
  add_test(NAME ubsan_demangle_overflow
    COMMAND demangle _Z999999999999999999999999999999999999999999999999foo)
  set_tests_properties(ubsan_demangle_overflow PROPERTIES
    PASS_REGULAR_EXPRESSION "Error in demangling"
    LABELS "ubsan")
endif ()

add_test(NAME test_exception COMMAND test_exception)
set_tests_properties(test_exception PROPERTIES
  PASS_REGULAR_EXPRESSION "exception Info:MyException")

set(FATAL_SIGNAL_TESTS
  segfault
  intdiv
  intdiv2
  intdiv3
  bus
  )

if (CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  list(APPEND FATAL_SIGNAL_TESTS ill)
endif ()

foreach(test_name ${FATAL_SIGNAL_TESTS})
  add_test(NAME ${test_name}
    COMMAND "${CMAKE_COMMAND}"
      "-DTEST_EXECUTABLE=$<TARGET_FILE:${test_name}>"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_failure.cmake")
endforeach()

add_executable(altstack_retry
  altstack_retry.c
  ../src/shbt_signal.c
  ../src/shbt_utils.c)
target_include_directories(altstack_retry PRIVATE
  "${CMAKE_BINARY_DIR}"
  "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(altstack_retry PRIVATE Threads::Threads)
set_target_properties(altstack_retry PROPERTIES
  LINK_FLAGS "-Wl,--wrap=sigaltstack -Wl,--wrap=malloc -Wl,--wrap=free")
add_test(NAME altstack_retry COMMAND altstack_retry)
if (SHBT_SANITIZER STREQUAL "address")
  set_tests_properties(altstack_retry PROPERTIES
    ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
    LABELS "asan")
endif ()

if (SHBT_SANITIZER STREQUAL "address" OR NOT SHBT_SANITIZER)
  add_executable(dlclose_cleanup dlclose_cleanup.c)
  target_include_directories(dlclose_cleanup PRIVATE
    "${CMAKE_BINARY_DIR}"
    "${CMAKE_SOURCE_DIR}/include")
  target_link_libraries(dlclose_cleanup PRIVATE
    Threads::Threads
    ${CMAKE_DL_LIBS})
  add_test(NAME dlclose_cleanup
    COMMAND dlclose_cleanup $<TARGET_FILE:shbt>)
  if (SHBT_SANITIZER STREQUAL "address")
    set_tests_properties(dlclose_cleanup PROPERTIES
      ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
      LABELS "asan")
  endif ()
endif ()

if (SHBT_SANITIZER STREQUAL "thread")
  add_executable(signal_config_race
    signal_config_race.c
    ../src/shbt_signal.c
    ../src/shbt_utils.c)
  target_include_directories(signal_config_race PRIVATE
    "${CMAKE_BINARY_DIR}"
    "${CMAKE_SOURCE_DIR}/include")
  target_link_libraries(signal_config_race PRIVATE Threads::Threads)
  add_test(NAME tsan_signal_config_race COMMAND signal_config_race)
  set_tests_properties(tsan_signal_config_race PROPERTIES
    LABELS "tsan")

  add_executable(signal_register_race
    signal_register_race.c
    ../src/shbt_signal.c
    ../src/shbt_utils.c)
  target_include_directories(signal_register_race PRIVATE
    "${CMAKE_BINARY_DIR}"
    "${CMAKE_SOURCE_DIR}/include")
  target_link_libraries(signal_register_race PRIVATE Threads::Threads)
  add_test(NAME tsan_signal_register_race COMMAND signal_register_race)
  set_tests_properties(tsan_signal_register_race PROPERTIES
    LABELS "tsan")
endif ()
