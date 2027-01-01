# Fuzz targets (SEC-1), one file each, with its corpus of seeds in
# corpus/<name>. With IOTC_FUZZ (the fuzz preset) each is a libFuzzer
# program, which scripts/check.sh runs briefly. Otherwise each is built
# with standalone.c, and runs its seeds as a unit test.
function(iotc_fuzz name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_compile_options(${name} PRIVATE ${IOTC_WARNINGS})
    if(IOTC_FUZZ)
        target_link_options(${name} PRIVATE -fsanitize=fuzzer)
    else()
        target_sources(${name} PRIVATE standalone.c)
        target_compile_definitions(${name} PRIVATE _POSIX_C_SOURCE=200809L)   # opendir(); C99 hides it
        add_test(NAME ${name} COMMAND ${name} ${CMAKE_CURRENT_SOURCE_DIR}/corpus/${name})
    endif()
endfunction()

iotc_fuzz(fuzz_recon iotc_recon)
iotc_fuzz(fuzz_licence iotc_recon)

# The client whole, over the unit tests' fake PAL and broker.
if(TARGET fake_pal)
    iotc_fuzz(fuzz_reg iotc_cfg_simple iotc_reg iotc_core iotc_transport_plain fake_identity fake_broker fake_pal
              iotc_json iotc_log_names iotc_log_compact)
    target_include_directories(fuzz_reg PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
    # What the client reads of a message too large for it.
    iotc_fuzz(fuzz_drop iotc_core iotc_transport_plain fake_identity fake_broker fake_pal iotc_json iotc_log_names
              iotc_log_compact)
    target_include_directories(fuzz_drop PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
    iotc_fuzz(fuzz_ref iotc_ref_commands iotc_ref_site iotc_recon fake_pal)
    # The health report's module alone, on a client that the target plays.
    iotc_fuzz(fuzz_health iotc_ref_modem iotc_health_recon played_client)
    target_include_directories(fuzz_health PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit)
    if(NOT IOTC_MQTT_V311)
        iotc_fuzz(fuzz_connack connack_same iotc_core iotc_transport_plain fake_identity fake_pal)
    endif()
endif()

if(IOTC_FWD)
    iotc_fuzz(fuzz_local_leg iotc_fwd)
    target_include_directories(fuzz_local_leg PRIVATE ${PROJECT_SOURCE_DIR}/src/fwd)
    iotc_fuzz(fuzz_rules iotc_fwd)
    target_include_directories(fuzz_rules PRIVATE ${PROJECT_SOURCE_DIR}/src/fwd)
endif()
