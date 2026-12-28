cmake_minimum_required(VERSION 3.20)
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "Minimum macOS version")
project(productivity_blocker LANGUAGES CXX OBJCXX)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_library(blocker src/resource.cpp src/schedule.cpp src/storage.cpp src/executor.cpp
    src/dns.cpp src/services.cpp src/observations.cpp src/hosts.cpp src/process.cpp src/macos_app.cpp src/macos_website.cpp src/macos_environment.cpp)
target_include_directories(blocker PUBLIC include)
target_link_libraries(blocker PUBLIC resolv "-framework Security" "-framework CoreFoundation")
target_compile_options(blocker PRIVATE -Wall -Wextra -Wpedantic)
add_executable(blocker-worker src/worker.cpp src/network_watch.cpp src/service_watch.cpp)
target_compile_options(blocker-worker PRIVATE -fblocks)
target_link_libraries(blocker-worker PRIVATE blocker pcap "-framework SystemConfiguration" "-framework CoreFoundation")
set(PBL_CLIENT_REQUIREMENT "never" CACHE STRING "Code signing requirement for authorized UI clients")
string(REPLACE "\\" "\\\\" PBL_ESCAPED_REQUIREMENT "${PBL_CLIENT_REQUIREMENT}")
string(REPLACE "\"" "\\\"" PBL_ESCAPED_REQUIREMENT "${PBL_ESCAPED_REQUIREMENT}")
add_executable(blocker-helper bridge/helper.mm)
target_compile_options(blocker-helper PRIVATE -fobjc-arc)
target_compile_definitions(blocker-helper PRIVATE PBL_CLIENT_REQUIREMENT="${PBL_ESCAPED_REQUIREMENT}")
target_link_libraries(blocker-helper PRIVATE blocker "-framework Foundation")
include(CTest)
if(BUILD_TESTING)
    add_executable(live-website-test tests/live_website.cpp)
    target_link_libraries(live-website-test PRIVATE blocker)
    add_executable(website-test tests/website.cpp)
    target_link_libraries(website-test PRIVATE blocker)
    add_test(NAME website COMMAND website-test)
    # Fake the hosts and pfctl boundaries. This test cannot invoke the live adapters.
    add_executable(firewall-test tests/firewall.cpp src/macos_website.cpp src/dns.cpp src/services.cpp
                   src/storage.cpp src/resource.cpp)
    target_include_directories(firewall-test PRIVATE include)
    target_link_libraries(firewall-test PRIVATE resolv)
    add_test(NAME firewall COMMAND firewall-test)
    add_executable(services-test tests/services.cpp)
    target_link_libraries(services-test PRIVATE blocker pcap)
    add_test(NAME services COMMAND services-test "${CMAKE_SOURCE_DIR}/assets/services/domains.txt")
    add_executable(recurrence-test tests/recurrence.cpp)
    target_link_libraries(recurrence-test PRIVATE blocker)
    add_test(NAME recurrence COMMAND recurrence-test)
    add_executable(app-test tests/app.cpp)
    target_link_libraries(app-test PRIVATE blocker)
    add_test(NAME app-replacement COMMAND app-test replacement)
    add_test(NAME app-restoration COMMAND app-test restoration)
    set_tests_properties(app-replacement app-restoration PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(xpc-auth-helper bridge/helper.mm)
    target_compile_options(xpc-auth-helper PRIVATE -fobjc-arc)
    target_compile_definitions(xpc-auth-helper PRIVATE PBL_AUTH_TEST=1)
    target_link_libraries(xpc-auth-helper PRIVATE blocker "-framework Foundation")
    add_executable(xpc-auth-client tests/xpc_client.mm)
    target_include_directories(xpc-auth-client PRIVATE bridge include)
    target_compile_options(xpc-auth-client PRIVATE -fobjc-arc)
    target_link_libraries(xpc-auth-client PRIVATE "-framework Foundation")
endif()

option(PBL_BUILD_APP "Build the native macOS app" ON)
if(PBL_BUILD_APP)
    find_program(SWIFTC_EXECUTABLE swiftc REQUIRED)
    if(BUILD_TESTING)
        set(STARTUP_TEST "${CMAKE_BINARY_DIR}/pbl-startup-test")
        add_custom_command(OUTPUT "${STARTUP_TEST}"
            COMMAND "${SWIFTC_EXECUTABLE}" -parse-as-library
                "${CMAKE_SOURCE_DIR}/ui/BlockerModel.swift" "${CMAKE_SOURCE_DIR}/tests/startup.swift"
                -o "${STARTUP_TEST}"
            DEPENDS ui/BlockerModel.swift tests/startup.swift VERBATIM)
        add_custom_target(startup-test ALL DEPENDS "${STARTUP_TEST}")
        add_test(NAME startup COMMAND "${STARTUP_TEST}")
    endif()
    set(APP_BUNDLE "${CMAKE_BINARY_DIR}/pbl.app")
    file(MAKE_DIRECTORY "${APP_BUNDLE}/Contents/MacOS")
    file(MAKE_DIRECTORY "${APP_BUNDLE}/Contents/Resources")
    configure_file(assets/AppIcon.icns "${APP_BUNDLE}/Contents/Resources/AppIcon.icns" COPYONLY)
    configure_file(ui/Info.plist "${APP_BUNDLE}/Contents/Info.plist" COPYONLY)
    file(GLOB UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/ui/*.swift")
    add_custom_command(
        OUTPUT "${APP_BUNDLE}/Contents/MacOS/pbl"
        COMMAND "${SWIFTC_EXECUTABLE}" -O -whole-module-optimization -parse-as-library
            -target "${CMAKE_SYSTEM_PROCESSOR}-apple-macosx14.0"
            ${UI_SOURCES}
            "${CMAKE_SOURCE_DIR}/bridge/BackendClient.swift"
            -I "${CMAKE_SOURCE_DIR}/include" -import-objc-header "${CMAKE_SOURCE_DIR}/bridge/BackendProtocol.h"
            -o "${APP_BUNDLE}/Contents/MacOS/pbl"
        DEPENDS ${UI_SOURCES} bridge/BackendClient.swift bridge/BackendProtocol.h include/config.h
        VERBATIM
    )
    add_custom_target(pbl-app DEPENDS "${APP_BUNDLE}/Contents/MacOS/pbl")
endif()
