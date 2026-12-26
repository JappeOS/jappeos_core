cmake_minimum_required(VERSION 3.31)
project(jappeos_authentication_agent)

set(CMAKE_CXX_STANDARD 20)

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)

pkg_check_modules(AUTH REQUIRED IMPORTED_TARGET
        polkit-agent-1 polkit-gobject-1 gio-2.0 libsystemd
)

include(FetchContent)
FetchContent_Declare(
        jappeos_daemon_core
        GIT_REPOSITORY https://github.com/JappeOS/jappeos_daemon_core.git
        GIT_TAG main-v1.11.1-1
)
FetchContent_MakeAvailable(jappeos_daemon_core)

set(JAPPEOS_AUTHENTICATION_AGENT_SOURCES
        src/authentication_agent.cpp
        src/authentication_agent.h
        src/authentication_session.cpp
        src/authentication_session.h
        src/polkit_agent_listener.cpp
        src/polkit_agent_listener.h
        src/authentication_agent_service.cpp
        src/authentication_agent_service.h
)

function(jappeos_configure_target target_name)
    target_include_directories(${target_name} PRIVATE src)
    target_compile_definitions(${target_name} PRIVATE POLKIT_AGENT_I_KNOW_API_IS_SUBJECT_TO_CHANGE)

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
            PkgConfig::AUTH
            jappeos_daemon_core::jappeos_daemon_core
    )

    set_target_properties(${target_name} PROPERTIES
            INSTALL_RPATH "$ORIGIN"
            BUILD_WITH_INSTALL_RPATH TRUE
    )
endfunction()

add_library(authentication_agent STATIC ${JAPPEOS_AUTHENTICATION_AGENT_SOURCES})
jappeos_configure_target(authentication_agent)

add_executable(jappeos_authentication_agent src/main.cpp)
target_link_libraries(jappeos_authentication_agent PRIVATE authentication_agent)
jappeos_configure_target(jappeos_authentication_agent)

install(TARGETS jappeos_authentication_agent
        RUNTIME DESTINATION "${CMAKE_INSTALL_LIBDIR}/jappeos_authentication_agent"
)

install(DIRECTORY data/dbus-1/interfaces/
        DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/interfaces"
        FILES_MATCHING PATTERN "*.xml"
)

set(AGENT_UNIT jappeos-authentication-agent.service)
configure_file(data/systemd/user/${AGENT_UNIT} ${AGENT_UNIT} @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${AGENT_UNIT}" DESTINATION lib/systemd/user)
install(DIRECTORY data/systemd/user/graphical-session.target.wants DESTINATION lib/systemd/user)

option(BUILD_TESTING "Build authentication agent tests" OFF)
if(BUILD_TESTING)
    enable_testing()
    find_program(DBUS_RUN_SESSION dbus-run-session REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    add_executable(agent_test_service tests/agent_test_service.cpp)
    target_link_libraries(agent_test_service PRIVATE authentication_agent)
    jappeos_configure_target(agent_test_service)
    add_test(NAME startup COMMAND ${DBUS_RUN_SESSION} --
            ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/agent_test.py
            $<TARGET_FILE:jappeos_authentication_agent> startup)
    set_tests_properties(startup PROPERTIES TIMEOUT 15)
    foreach(scenario conversations registration)
        add_test(NAME ${scenario} COMMAND ${DBUS_RUN_SESSION} --
                ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/agent_test.py
                $<TARGET_FILE:agent_test_service> ${scenario})
        set_tests_properties(${scenario} PROPERTIES TIMEOUT 30)
    endforeach()
endif()
