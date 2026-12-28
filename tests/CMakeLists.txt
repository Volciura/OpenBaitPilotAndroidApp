cmake_minimum_required(VERSION 3.22)
project(AutopilotBridgeTests LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Core Network Test Concurrent Sql)
enable_testing()
add_library(boat_logs STATIC
    ../KoggerApp-master/src/fishing_journal.cpp ../KoggerApp-master/src/fishing_journal.h
    ../KoggerApp-master/src/fishing_sync.cpp ../KoggerApp-master/src/fishing_sync.h
    ../KoggerApp-master/src/sd_backup_transfer.cpp ../KoggerApp-master/src/sd_backup_transfer.h
    ../KoggerApp-master/src/sd_backup_store.cpp ../KoggerApp-master/src/sd_backup_store.h
    ../KoggerApp-master/src/boat_log_transfer.cpp ../KoggerApp-master/src/boat_log_transfer.h
    ../KoggerApp-master/src/boat_log_store.cpp ../KoggerApp-master/src/boat_log_store.h)
target_include_directories(boat_logs PUBLIC ../KoggerApp-master/src)
target_link_libraries(boat_logs PUBLIC Qt6::Core Qt6::Concurrent Qt6::Sql)
add_executable(fishing_journal_test fishing_journal_test.cpp)
target_link_libraries(fishing_journal_test PRIVATE boat_logs Qt6::Test)
add_test(NAME fishing_journal COMMAND fishing_journal_test)
add_executable(boat_log_store_test boat_log_store_test.cpp)
target_link_libraries(boat_log_store_test PRIVATE boat_logs Qt6::Test)
add_test(NAME boat_log_store COMMAND boat_log_store_test)
add_executable(sd_backup_store_test sd_backup_store_test.cpp)
target_link_libraries(sd_backup_store_test PRIVATE boat_logs Qt6::Test)
add_test(NAME sd_backup_store COMMAND sd_backup_store_test)
add_executable(autopilot_bridge_test autopilot_bridge_test.cpp
    ../KoggerApp-master/src/autopilot_bridge.cpp
    ../KoggerApp-master/src/autopilot_bridge.h)
target_include_directories(autopilot_bridge_test PRIVATE ../KoggerApp-master/src)
target_link_libraries(autopilot_bridge_test PRIVATE boat_logs Qt6::Core Qt6::Network Qt6::Test)
add_test(NAME autopilot_bridge COMMAND autopilot_bridge_test)

# Integration test against the actual STM32 parser, not an invented server protocol.
set(OBP_FIRMWARE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../OpenBaitPilot" CACHE PATH "STM32 project")
if(EXISTS "${OBP_FIRMWARE_DIR}/Core/Src/bridge_protocol.c")
    set(FIRMWARE_MODULES bridge_protocol autopilot power_safety ap_settings ap_storage waypoints navigation smart_course_hold mission scan_planner actuators)
    # Keep the integration test compatible with both existing and extended STM32 trees.
    foreach(module IN ITEMS approach maneuver smart_scan boat_log)
        if(EXISTS "${OBP_FIRMWARE_DIR}/Core/Src/${module}.c")
            list(APPEND FIRMWARE_MODULES "${module}")
        endif()
    endforeach()
    set(FIRMWARE_SOURCES)
    foreach(module IN LISTS FIRMWARE_MODULES)
        list(APPEND FIRMWARE_SOURCES "${OBP_FIRMWARE_DIR}/Core/Src/${module}.c")
    endforeach()
    add_library(firmware_protocol STATIC ${FIRMWARE_SOURCES})
    set_target_properties(firmware_protocol PROPERTIES AUTOMOC OFF)
    target_include_directories(firmware_protocol PUBLIC "${OBP_FIRMWARE_DIR}/Core/Inc")
    if(EXISTS "${OBP_FIRMWARE_DIR}/Core/Inc/fishing_journal.h")
        add_executable(fishing_sync_test fishing_sync_test.cpp
            ../KoggerApp-master/src/autopilot_bridge.cpp ../KoggerApp-master/src/autopilot_bridge.h)
        target_link_libraries(fishing_sync_test PRIVATE boat_logs firmware_protocol Qt6::Network Qt6::Test)
        add_test(NAME fishing_sync COMMAND fishing_sync_test)
    endif()
    add_executable(waypoint_sync_test waypoint_sync_test.cpp ../KoggerApp-master/src/autopilot_bridge.cpp ../KoggerApp-master/src/autopilot_bridge.h)
    target_include_directories(waypoint_sync_test PRIVATE ../KoggerApp-master/src)
    target_link_libraries(waypoint_sync_test PRIVATE boat_logs firmware_protocol Qt6::Core Qt6::Network Qt6::Test)
    add_test(NAME waypoint_sync COMMAND waypoint_sync_test)
    if(EXISTS "${OBP_FIRMWARE_DIR}/tests/support/archive_ram_disk.h")
        add_executable(log_sync_test log_sync_test.cpp log_fixture.c
            ../KoggerApp-master/src/autopilot_bridge.cpp ../KoggerApp-master/src/autopilot_bridge.h
            "${OBP_FIRMWARE_DIR}/Core/Src/sd_logger.c"
            "${OBP_FIRMWARE_DIR}/Core/Src/obp_archive.c"
            "${OBP_FIRMWARE_DIR}/Core/Src/fatfs_volume.c")
        target_include_directories(log_sync_test PRIVATE "${OBP_FIRMWARE_DIR}/tests")
        target_link_libraries(log_sync_test PRIVATE boat_logs firmware_protocol Qt6::Network Qt6::Test)
        add_test(NAME log_sync COMMAND log_sync_test)
        if(EXISTS "${OBP_FIRMWARE_DIR}/Core/Src/sd_backup.c")
            add_executable(sd_backup_sync_test sd_backup_sync_test.cpp sd_backup_fixture.c
                ../KoggerApp-master/src/autopilot_bridge.cpp ../KoggerApp-master/src/autopilot_bridge.h
                "${OBP_FIRMWARE_DIR}/Core/Src/sd_backup.c"
                "${OBP_FIRMWARE_DIR}/Core/Src/bbx_sink.c"
                "${OBP_FIRMWARE_DIR}/Core/Src/sd_logger.c"
                "${OBP_FIRMWARE_DIR}/Core/Src/obp_archive.c"
                "${OBP_FIRMWARE_DIR}/Core/Src/fatfs_volume.c")
            target_include_directories(sd_backup_sync_test PRIVATE "${OBP_FIRMWARE_DIR}/tests")
            target_link_libraries(sd_backup_sync_test PRIVATE boat_logs firmware_protocol Qt6::Network Qt6::Test)
            add_test(NAME sd_backup_sync COMMAND sd_backup_sync_test)
        endif()
    endif()
endif()

add_executable(navigation_freshness_test navigation_freshness_test.cpp
    ../KoggerApp-master/src/autopilot_bridge.cpp ../KoggerApp-master/src/autopilot_bridge.h)
target_include_directories(navigation_freshness_test PRIVATE ../KoggerApp-master/src)
target_link_libraries(navigation_freshness_test PRIVATE boat_logs Qt6::Core Qt6::Network Qt6::Test)
add_test(NAME navigation_freshness COMMAND navigation_freshness_test)

# The controller accepts a frozen sample source. The live Kogger Dataset adapter
# is compiled only in the Android app, keeping host tests independent of Qt Quick.
add_library(carpspot STATIC
    ../KoggerApp-master/src/carpspot_echo.cpp
    ../KoggerApp-master/src/carpspot_acoustics.cpp
    ../KoggerApp-master/src/carpspot_model.cpp
    ../KoggerApp-master/src/carpspot_weather.cpp
    ../KoggerApp-master/src/carpspot_survey.cpp
    ../KoggerApp-master/src/carpspot_advisor.cpp ../KoggerApp-master/src/carpspot_advisor.h)
target_link_libraries(carpspot PUBLIC boat_logs Qt6::Network)
foreach(part IN ITEMS model survey advisor echo acoustics)
    set(t carpspot_${part}_test)
    add_executable(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE carpspot Qt6::Test)
    add_test(NAME carpspot_${part} COMMAND ${t})
endforeach()
if(EXISTS "${OBP_FIRMWARE_DIR}/tools/carpspot/example.json")
    target_compile_definitions(carpspot_model_test PRIVATE OBP_FIRMWARE_DIR="${OBP_FIRMWARE_DIR}")
endif()
