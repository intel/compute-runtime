#
# Copyright (C) 2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

set_property(GLOBAL APPEND PROPERTY LEO_TEST_SOURCES
             ${CMAKE_CURRENT_SOURCE_DIR}/buffer_fixture.h
             ${CMAKE_CURRENT_SOURCE_DIR}/captured_api.h
             ${CMAKE_CURRENT_SOURCE_DIR}/capturing_command_list.h
             ${CMAKE_CURRENT_SOURCE_DIR}/capturing_command_list_args.h
             ${CMAKE_CURRENT_SOURCE_DIR}/capturing_context.h
             ${CMAKE_CURRENT_SOURCE_DIR}/command_list_create_hook.h
             ${CMAKE_CURRENT_SOURCE_DIR}/command_list_create_immediate_hook.h
             ${CMAKE_CURRENT_SOURCE_DIR}/failing_event_creation_hook.h
             ${CMAKE_CURRENT_SOURCE_DIR}/fill_image_builtin_kernel_lib.h
             ${CMAKE_CURRENT_SOURCE_DIR}/image_destroy_fixture.h
             ${CMAKE_CURRENT_SOURCE_DIR}/kernel_image_arg.h
             ${CMAKE_CURRENT_SOURCE_DIR}/leo_capture_fixture.h
             ${CMAKE_CURRENT_SOURCE_DIR}/leo_capture_fixture.cpp
             ${CMAKE_CURRENT_SOURCE_DIR}/leo_context_fixture.h
             ${CMAKE_CURRENT_SOURCE_DIR}/leo_event_callbacks_fixture.h
             ${CMAKE_CURRENT_SOURCE_DIR}/mock_l0_sampler.h
             ${CMAKE_CURRENT_SOURCE_DIR}/mock_sharing_handler.h
             ${CMAKE_CURRENT_SOURCE_DIR}/ocl_fixture.h
             ${CMAKE_CURRENT_SOURCE_DIR}/ocl_fixture.cpp
             ${CMAKE_CURRENT_SOURCE_DIR}/white_box_event.h
)

set_property(GLOBAL APPEND PROPERTY LEO_MT_TEST_SOURCES
             ${CMAKE_CURRENT_SOURCE_DIR}/capturing_command_list.h
             ${CMAKE_CURRENT_SOURCE_DIR}/capturing_command_list_args.h
             ${CMAKE_CURRENT_SOURCE_DIR}/capturing_context.h
             ${CMAKE_CURRENT_SOURCE_DIR}/command_list_create_immediate_hook.h
             ${CMAKE_CURRENT_SOURCE_DIR}/image_destroy_fixture.h
             ${CMAKE_CURRENT_SOURCE_DIR}/leo_event_callbacks_fixture.h
             ${CMAKE_CURRENT_SOURCE_DIR}/ocl_fixture.h
             ${CMAKE_CURRENT_SOURCE_DIR}/ocl_fixture.cpp
             ${CMAKE_CURRENT_SOURCE_DIR}/white_box_event.h
)
