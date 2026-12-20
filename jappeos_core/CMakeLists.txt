cmake_minimum_required(VERSION 3.31)
project(jappeos_core)

set(CMAKE_CXX_STANDARD 20)

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)

pkg_check_modules(DBUS REQUIRED dbus-1)
pkg_check_modules(PAM REQUIRED pam)
pkg_check_modules(GLIB REQUIRED glib-2.0)
pkg_check_modules(LIBNM REQUIRED libnm)
pkg_check_modules(PIPEWIRE REQUIRED libpipewire-0.3)
pkg_check_modules(PULSE REQUIRED libpulse)
pkg_check_modules(PULSE_GLIB REQUIRED libpulse-mainloop-glib)
pkg_check_modules(UDEV REQUIRED libudev)
pkg_check_modules(PARTED REQUIRED libparted)
pkg_check_modules(ICU_74 REQUIRED icu-uc icu-i18n)
pkg_check_modules(XKBREGISTRY REQUIRED xkbregistry)

include(FetchContent)
FetchContent_Declare(
        nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.11.3
)
FetchContent_MakeAvailable(nlohmann_json)

set(JAPPEOS_COMMON_SOURCES
        src/main.cpp
        src/application.cpp
        src/application.h
        src/globals.h
        src/application_state.def
        src/event.h
        src/logger.cpp
        src/logger.h
        src/dbus/dbus_wrapper.h
        src/dbus/dbus_wrapper.cpp
        src/services/service.h
        src/services/service.cpp
        src/services/logger/logger_service.h
        src/services/logger/stdout_logger.cpp
        src/services/logger/stdout_logger.h
        src/services/watchdog/watchdog_service.cpp
        src/services/watchdog/watchdog_service.h
        src/utils/jos_exception.h
        src/utils/dbus_utils.h
)

set(JAPPEOS_SYSTEM_SOURCES
        src/utils/dbus_peer.cpp
        src/utils/dbus_peer.h
        src/utils/scope_guard.h
        src/utils/command_runner.cpp
        src/utils/command_runner.h
        src/services/account_manager/account_manager_service.cpp
        src/services/account_manager/account_manager_service.h
        src/services/power_manager/power_manager_service.cpp
        src/services/power_manager/power_manager_service.h
        src/services/power_manager/power_device.cpp
        src/services/power_manager/power_device.h
        src/services/network_manager/network_manager_service.cpp
        src/services/network_manager/network_manager_service.h
        src/services/network_manager/network_device.h
        src/services/network_manager/network_access_point.h
        src/services/network_manager/network_device.cpp
        src/services/network_manager/network_access_point.cpp
        src/services/network_manager/network_connection.cpp
        src/services/network_manager/network_connection.h
        src/services/network_manager/network_device_def.h
        src/services/network_manager/network_connection_def.h
        src/services/session_manager/session_manager_service.cpp
        src/services/session_manager/session_manager_service.h
        src/services/session_manager/user_manager_watch.h
        src/services/locale/locale_service.cpp
        src/services/locale/locale_service.h
        src/services/installer/installer_service.cpp
        src/services/installer/installer_service.h
        src/services/installer/install_step.h
        src/services/installer/installer_def.h
        src/services/installer/install_storage_data_builder.cpp
        src/services/installer/install_storage_data_builder.h
        src/services/installer/install_controller.cpp
        src/services/installer/install_controller.h
        src/services/installer/install_data.h
        src/services/installer/install_state.h
        src/services/installer/steps/validate_install_step.cpp
        src/services/installer/steps/validate_install_step.h
        src/services/installer/steps/install_dummy_step.cpp
        src/services/installer/steps/install_dummy_step.h
        src/services/installer/steps/partition_step.cpp
        src/services/installer/steps/partition_step.h
        src/services/installer/steps/format_step.cpp
        src/services/installer/steps/format_step.h
        src/services/installer/steps/mount_step.cpp
        src/services/installer/steps/mount_step.h
        src/services/installer/steps/install_rootfs_step.cpp
        src/services/installer/steps/install_rootfs_step.h
        src/services/installer/steps/generate_fstab_step.cpp
        src/services/installer/steps/generate_fstab_step.h
        src/services/installer/steps/configure_system_step.cpp
        src/services/installer/steps/configure_system_step.h
        src/services/installer/steps/install_bootloader_step.cpp
        src/services/installer/steps/install_bootloader_step.h
        src/services/installer/steps/cleanup_step.cpp
        src/services/installer/steps/cleanup_step.h
        src/services/installer/init_boot_file.h
        src/services/system_setup/system_setup_service.cpp
        src/services/system_setup/system_setup_service.h
        src/services/driver_manager/driver_manager_service.cpp
        src/services/driver_manager/driver_manager_service.h
        src/utils/os_utils.h
)

set(JAPPEOS_SESSION_SOURCES
        src/services/session_host/session_host_service.cpp
        src/services/session_host/session_host_service.h
        src/services/audio/audio_service.cpp
        src/services/audio/audio_service.h
        src/services/audio/audio_device.cpp
        src/services/audio/audio_device.h
        src/services/audio/audio_stream.cpp
        src/services/audio/audio_stream.h
        src/services/audio_pulse/audio_service.cpp
        src/services/audio_pulse/audio_service.h
        src/services/audio_pulse/audio_device.cpp
        src/services/audio_pulse/audio_device.h
        src/services/audio_pulse/audio_stream.cpp
        src/services/audio_pulse/audio_stream.h
)

function(jappeos_configure_target target_name)
    target_include_directories(${target_name} PRIVATE
            ${DBUS_INCLUDE_DIRS}
            ${DBUS_INCLUDE_DIRS}/../dbus-1.0
            ${DBUS_LIBDIR}/dbus-1.0/include
            ${PAM_INCLUDE_DIRS}
            ${GLIB_INCLUDE_DIRS}
            ${LIBNM_INCLUDE_DIRS}
            ${PIPEWIRE_INCLUDE_DIRS}
            ${PULSE_INCLUDE_DIRS}
            ${PULSE_GLIB_INCLUDE_DIRS}
            ${UDEV_INCLUDE_DIRS}
            ${PARTED_INCLUDE_DIRS}
            ${ICU_74_INCLUDE_DIRS}
            ${XKBREGISTRY_INCLUDE_DIRS}
    )

    target_compile_options(${target_name} PRIVATE
            -march=x86-64
            -mtune=generic
            -fno-lto
            -mno-avx
            -mno-avx2
            -mno-fma
            -mno-bmi
            -mno-bmi2
            -mno-sse4.1
            -mno-sse4.2
            $<$<CONFIG:Debug>:-O0 -g>
            $<$<CONFIG:Release>:-O2 -g -fno-omit-frame-pointer>
            ${DBUS_CFLAGS_OTHER}
            ${PAM_CFLAGS_OTHER}
            ${GLIB_CFLAGS_OTHER}
            ${LIBNM_CFLAGS_OTHER}
            ${PIPEWIRE_CFLAGS_OTHER}
            ${PULSE_CFLAGS_OTHER}
            ${PULSE_GLIB_CFLAGS_OTHER}
            ${UDEV_CFLAGS_OTHER}
            ${PARTED_CFLAGS_OTHER}
            ${ICU_74_CFLAGS_OTHER}
            ${XKBREGISTRY_CFLAGS_OTHER}
    )

    target_link_options(${target_name} PRIVATE
            $<$<CONFIG:Debug>:-rdynamic>
    )

    target_link_libraries(${target_name} PRIVATE
            ${DBUS_LIBRARIES}
            ${PAM_LIBRARIES}
            ${GLIB_LIBRARIES}
            ${LIBNM_LIBRARIES}
            ${PIPEWIRE_LIBRARIES}
            ${PULSE_LIBRARIES}
            ${PULSE_GLIB_LIBRARIES}
            ${UDEV_LIBRARIES}
            ${PARTED_LIBRARIES}
            ${ICU_74_LIBRARIES}
            ${XKBREGISTRY_LIBRARIES}
            nlohmann_json::nlohmann_json
    )

    set_target_properties(${target_name} PROPERTIES
            INSTALL_RPATH "$ORIGIN"
            BUILD_WITH_INSTALL_RPATH TRUE
    )
endfunction()

add_executable(jappeos_core
        ${JAPPEOS_COMMON_SOURCES}
        ${JAPPEOS_SYSTEM_SOURCES}
)
target_compile_definitions(jappeos_core PRIVATE JAPPEOS_DAEMON_SYSTEM)
jappeos_configure_target(jappeos_core)

add_executable(jappeos_session
        ${JAPPEOS_COMMON_SOURCES}
        ${JAPPEOS_SESSION_SOURCES}
)
target_compile_definitions(jappeos_session PRIVATE JAPPEOS_DAEMON_SESSION)
jappeos_configure_target(jappeos_session)

install(TARGETS jappeos_core jappeos_session
        RUNTIME DESTINATION "${CMAKE_INSTALL_LIBDIR}/jappeos_core"
)

install(FILES data/jappeos_core/driver_manager/drivers_list.json
        DESTINATION "${CMAKE_INSTALL_FULL_SYSCONFDIR}/jappeos_core/driver_manager"
        PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)

install(DIRECTORY data/dbus-1/interfaces/
        DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/interfaces"
        FILES_MATCHING PATTERN "*.xml"
)

install(DIRECTORY data/dbus-1/system-services/
        DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/system-services"
        FILES_MATCHING PATTERN "*.service"
)

install(DIRECTORY data/dbus-1/system.d/
        DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/system.d"
        FILES_MATCHING PATTERN "*.conf"
)

install(DIRECTORY data/systemd/system/
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/systemd/system"
        FILES_MATCHING PATTERN "*.service"
)

install(DIRECTORY data/systemd/user/
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/systemd/user"
)

install(DIRECTORY data/pam.d/
        DESTINATION "${CMAKE_INSTALL_FULL_SYSCONFDIR}/pam.d"
)

# Optional isolated regression harness; it never runs Application::Run().
option(JAPPEOS_BUILD_NETWORK_TESTS "Build isolated NetworkManager integration harness" OFF)
if(JAPPEOS_BUILD_NETWORK_TESTS)
    set(network_test_sources ${JAPPEOS_COMMON_SOURCES} ${JAPPEOS_SYSTEM_SOURCES})
    list(REMOVE_ITEM network_test_sources src/main.cpp)
    add_executable(network_device_harness tests/network_device_harness.cpp ${network_test_sources})
    target_compile_definitions(network_device_harness PRIVATE JAPPEOS_DAEMON_SYSTEM)
    jappeos_configure_target(network_device_harness)
    enable_testing()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME network_device_rename
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/network_device_rename_test.py
            $<TARGET_FILE:network_device_harness>)
    set_tests_properties(network_device_rename PROPERTIES TIMEOUT 45)
endif()
