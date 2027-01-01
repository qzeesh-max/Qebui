cmake_minimum_required(VERSION 3.16)
project(qebui VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-Wall -Wextra -Werror)
endif()

# Core emulator-agnostic Intel DSA library
add_library(qebui_dsa STATIC
    core/dsa_device.c
    core/dsa_engine.c
    core/dsa_portal.c
    core/dsa_crc_dif.c
)
target_include_directories(qebui_dsa PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Dynamic dlopen()-able C plugin ABI library
add_library(qebui_dsa_plugin SHARED
    core/dsa_plugin_abi.c
)
target_link_libraries(qebui_dsa_plugin PRIVATE qebui_dsa)
target_include_directories(qebui_dsa_plugin PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Standalone vfio-user server daemon (QEMU 10.1+ & Cloud Hypervisor)
add_executable(qebui-dsa-vfio-user
    adapters/vfio-user/dsa_vfio_user.c
)
target_link_libraries(qebui-dsa-vfio-user PRIVATE qebui_dsa)
target_include_directories(qebui-dsa-vfio-user PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/adapters/vfio-user
)

# Compile-check Bochs & VirtualBox plugin adapters against standalone API shims
option(QEBUI_BUILD_ADAPTER_CHECKS "Build standalone compile checks for Bochs and VirtualBox adapters" ON)
if(QEBUI_BUILD_ADAPTER_CHECKS)
    add_library(qebui_dsa_bochs_check STATIC
        adapters/bochs/intel_dsa_bochs.cc
    )
    target_compile_definitions(qebui_dsa_bochs_check PRIVATE QEBUI_BOCHS_STANDALONE_CHECK)
    target_link_libraries(qebui_dsa_bochs_check PRIVATE qebui_dsa)

    add_library(qebui_dsa_vbox_check STATIC
        adapters/virtualbox/intel_dsa_vbox.c
    )
    target_compile_definitions(qebui_dsa_vbox_check PRIVATE QEBUI_VBOX_STANDALONE_CHECK)
    target_link_libraries(qebui_dsa_vbox_check PRIVATE qebui_dsa)
endif()

# Tests
enable_testing()

add_executable(test_core_regs tests/test_core_regs.c)
target_link_libraries(test_core_regs PRIVATE qebui_dsa)
add_test(NAME test_core_regs COMMAND test_core_regs)
set_tests_properties(test_core_regs PROPERTIES LABELS "host")

add_executable(test_core_ops tests/test_core_ops.c)
target_link_libraries(test_core_ops PRIVATE qebui_dsa)
add_test(NAME test_core_ops COMMAND test_core_ops)
set_tests_properties(test_core_ops PROPERTIES LABELS "host")

add_executable(test_plugin_abi tests/test_plugin_abi.c)
target_link_libraries(test_plugin_abi PRIVATE qebui_dsa ${CMAKE_DL_LIBS})
add_test(NAME test_plugin_abi COMMAND test_plugin_abi $<TARGET_FILE:qebui_dsa_plugin>)
set_tests_properties(test_plugin_abi PROPERTIES LABELS "host")

add_executable(test_vfio_user tests/test_vfio_user.c)
target_include_directories(test_vfio_user PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME test_vfio_user COMMAND test_vfio_user $<TARGET_FILE:qebui-dsa-vfio-user>)
set_tests_properties(test_vfio_user PROPERTIES LABELS "host")

if(QEBUI_BUILD_ADAPTER_CHECKS)
    add_executable(test_bochs_adapter tests/test_bochs_adapter.cc)
    target_link_libraries(test_bochs_adapter PRIVATE qebui_dsa_bochs_check)
    target_include_directories(test_bochs_adapter PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    add_test(NAME test_bochs_adapter COMMAND test_bochs_adapter)
    set_tests_properties(test_bochs_adapter PROPERTIES LABELS "host")

    add_executable(test_vbox_adapter tests/test_vbox_adapter.c)
    target_link_libraries(test_vbox_adapter PRIVATE qebui_dsa_vbox_check)
    target_include_directories(test_vbox_adapter PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    add_test(NAME test_vbox_adapter COMMAND test_vbox_adapter)
    set_tests_properties(test_vbox_adapter PROPERTIES LABELS "host")
endif()

option(QEBUI_ENABLE_QEMU_DML_TEST "Register QEMU + Intel DML hardware-path end-to-end test in CTest" ON)
if(QEBUI_ENABLE_QEMU_DML_TEST)
    add_test(NAME test_qemu_dml COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_qemu_dml.sh)
    set_tests_properties(test_qemu_dml PROPERTIES
        LABELS "qemu;dml;e2e"
        SKIP_RETURN_CODE 77
        TIMEOUT 600
    )
endif()
