# SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.5)

find_package(GTest REQUIRED)

# 1. TaskRegistry unit tests
add_executable(test_task_registry
    test_task_registry.cpp
    ../src/task_registry.cpp
)
target_include_directories(test_task_registry PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)
target_link_libraries(test_task_registry PRIVATE
    GTest::gtest
    GTest::gtest_main
    pthread
)
add_test(NAME TaskRegistryTest COMMAND test_task_registry)
set_tests_properties(TaskRegistryTest PROPERTIES TIMEOUT 30)

# 2. GpdataWriter unit tests
add_executable(test_gpdata_writer
    test_gpdata_writer.cpp
    ../src/gpdata_writer.cpp
)
target_include_directories(test_gpdata_writer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)
target_link_libraries(test_gpdata_writer PRIVATE
    GTest::gtest
    GTest::gtest_main
    pthread
)
add_test(NAME GpdataWriterTest COMMAND test_gpdata_writer)
set_tests_properties(GpdataWriterTest PROPERTIES TIMEOUT 30)

# 3a. SchedstatMonitor unit tests (CONFIG_TRACE_BPF_EVENT disabled)
add_executable(test_schedstat_monitor
    test_schedstat_monitor.cpp
    ../src/schedstat_monitor.cpp
)
target_include_directories(test_schedstat_monitor BEFORE PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/mock_bpf
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)
target_compile_options(test_schedstat_monitor PRIVATE -UCONFIG_TRACE_BPF_EVENT)
target_link_libraries(test_schedstat_monitor PRIVATE
    GTest::gtest
    GTest::gtest_main
    pthread
)
add_test(NAME SchedstatMonitorTest COMMAND test_schedstat_monitor)
set_tests_properties(SchedstatMonitorTest PROPERTIES TIMEOUT 30)

# 3b. SchedstatMonitor unit tests (CONFIG_TRACE_BPF_EVENT enabled with mock libbpf/skel)
add_executable(test_schedstat_monitor_bpf_event
    test_schedstat_monitor.cpp
    ../src/schedstat_monitor.cpp
)
target_include_directories(test_schedstat_monitor_bpf_event BEFORE PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/mock_bpf
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)
target_compile_definitions(test_schedstat_monitor_bpf_event PRIVATE
    CONFIG_TRACE_BPF_EVENT=1
)
target_link_libraries(test_schedstat_monitor_bpf_event PRIVATE
    GTest::gtest
    GTest::gtest_main
    pthread
)
add_test(NAME SchedstatMonitorBpfEventTest COMMAND test_schedstat_monitor_bpf_event)
set_tests_properties(SchedstatMonitorBpfEventTest PROPERTIES TIMEOUT 30)

# 4. FaultMonitor unit tests (with mock libbpf ring buffer)
add_executable(test_fault_monitor
    test_fault_monitor.cpp
    ../src/fault_monitor.cpp
)
target_include_directories(test_fault_monitor BEFORE PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/mock_bpf
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)
target_link_libraries(test_fault_monitor PRIVATE
    GTest::gtest
    GTest::gtest_main
    pthread
)
add_test(NAME FaultMonitorTest COMMAND test_fault_monitor)
set_tests_properties(FaultMonitorTest PROPERTIES TIMEOUT 30)

# 5. TimerMaster unit tests (with mock BpfLoader)
add_executable(test_timer_master
    test_timer_master.cpp
    ../src/timer_master.cpp
)
target_include_directories(test_timer_master PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)
target_link_libraries(test_timer_master PRIVATE
    GTest::gtest
    GTest::gtest_main
    pthread
    rt
)
add_test(NAME TimerMasterTest COMMAND test_timer_master)
set_tests_properties(TimerMasterTest PROPERTIES TIMEOUT 30)
