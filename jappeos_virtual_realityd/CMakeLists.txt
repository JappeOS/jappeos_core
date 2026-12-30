cmake_minimum_required(VERSION 3.31)
project(jappeos_virtual_realityd)

set(CMAKE_CXX_STANDARD 20)

include(GNUInstallDirs)
find_package(Threads REQUIRED)
set(WIVRN_SERVER_PATH "/usr/bin/wivrn-server" CACHE FILEPATH "WiVRn server executable")

find_package(PkgConfig REQUIRED)

include(FetchContent)
FetchContent_Declare(
        jappeos_daemon_core
        GIT_REPOSITORY https://github.com/JappeOS/jappeos_daemon_core.git
        GIT_TAG main-v1.11.2-1
)
FetchContent_MakeAvailable(jappeos_daemon_core)

set(JAPPEOS_VIRTUAL_REALITYD_SOURCES
        src/main.cpp
        src/virtual_reality_service.cpp
        src/virtual_reality_service.h
        src/backends/wivrn_backend.cpp
        src/backends/wivrn_backend.h
        src/process/managed_process.cpp
        src/process/managed_process.h
)

function(jappeos_configure_target target_name)
    #target_include_directories(${target_name} PRIVATE
    #)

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
    )

    target_link_options(${target_name} PRIVATE
            $<$<CONFIG:Debug>:-rdynamic>
    )

    target_link_libraries(${target_name} PRIVATE
            jappeos_daemon_core::jappeos_daemon_core
            Threads::Threads
    )

    set_target_properties(${target_name} PROPERTIES
            INSTALL_RPATH "$ORIGIN"
            BUILD_WITH_INSTALL_RPATH TRUE
    )
endfunction()

add_executable(jappeos_virtual_realityd
        ${JAPPEOS_VIRTUAL_REALITYD_SOURCES}
)
jappeos_configure_target(jappeos_virtual_realityd)
target_compile_definitions(jappeos_virtual_realityd PRIVATE WIVRN_SERVER_PATH="${WIVRN_SERVER_PATH}")

install(TARGETS jappeos_virtual_realityd
        RUNTIME DESTINATION "${CMAKE_INSTALL_LIBDIR}/jappeos_virtual_realityd"
)

install(DIRECTORY data/dbus-1/interfaces/
        DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/interfaces"
        FILES_MATCHING PATTERN "*.xml"
)

install(DIRECTORY data/dbus-1/services/
        DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/services" OPTIONAL
        FILES_MATCHING PATTERN "*.service"
)

configure_file(
        data/systemd/user/jappeos-virtual-realityd.service
        ${CMAKE_CURRENT_BINARY_DIR}/jappeos-virtual-realityd.service
        @ONLY
)

install(FILES "${CMAKE_CURRENT_BINARY_DIR}/jappeos-virtual-realityd.service"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/systemd/user"
)

install(DIRECTORY data/systemd/user/graphical-session.target.wants
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/systemd/user"
)

# Optional ManagedProcess regression tests.
option(JAPPEOS_BUILD_PROCESS_TESTS "Build ManagedProcess regression tests" OFF)
if(JAPPEOS_BUILD_PROCESS_TESTS)
    add_executable(managed_process_test
            tests/managed_process_test.cpp
            src/process/managed_process.cpp
    )
    target_include_directories(managed_process_test PRIVATE src/process)
    target_link_libraries(managed_process_test PRIVATE Threads::Threads)

    enable_testing()
    add_test(NAME managed_process COMMAND managed_process_test)
    set_tests_properties(managed_process PROPERTIES TIMEOUT 20)
endif()