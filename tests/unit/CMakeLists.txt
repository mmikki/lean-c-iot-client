# Unit tests on the host (TEST-1), with Unity and a fake PAL.
if(NOT EXISTS ${THIRD}/unity/src/unity.c)
    message(FATAL_ERROR "Unity is missing: run scripts/fetch.sh")
endif()

add_library(unity STATIC ${THIRD}/unity/src/unity.c)
target_include_directories(unity PUBLIC ${THIRD}/unity/src)

add_library(fake_pal STATIC fake_pal.c)
target_link_libraries(fake_pal PUBLIC iotc_core iotc_json iotc_log_names ${CMAKE_DL_LIBS})
target_include_directories(fake_pal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(fake_pal SYSTEM PRIVATE ${P11KIT_INCLUDE_DIRS})
target_compile_options(fake_pal PRIVATE ${IOTC_WARNINGS})

# The plain transport, without TLS: for tests only (src/core/transport.h,
# TLS-4).
add_library(iotc_transport_plain STATIC ${PROJECT_SOURCE_DIR}/src/core/transport_plain.c)
target_link_libraries(iotc_transport_plain PUBLIC iotc_core)
target_include_directories(iotc_transport_plain PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_compile_options(iotc_transport_plain PRIVATE ${IOTC_WARNINGS})

# A broker's side of MQTT, scripted on the fake PAL's socket.
add_library(fake_broker STATIC fake_broker.c)
target_link_libraries(fake_broker PUBLIC fake_pal iotc_core)
target_compile_options(fake_broker PRIVATE ${IOTC_WARNINGS})

# The identity the core's tests use: no token (src/core/identity.h).
add_library(fake_identity STATIC fake_identity.c)
target_link_libraries(fake_identity PUBLIC iotc_core)
target_include_directories(fake_identity PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_compile_options(fake_identity PRIVATE ${IOTC_WARNINGS})

# The connected client fixture the core's tests share.
add_library(fixture STATIC fixture.c)
target_link_libraries(fixture PUBLIC fake_broker fake_pal iotc_core unity)
target_include_directories(fixture PUBLIC ${PROJECT_SOURCE_DIR}/src/core)
target_compile_options(fixture PRIVATE ${IOTC_WARNINGS})

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# One executable per test file, named after it.
function(iotc_unit_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE fixture iotc_core iotc_transport_plain fake_identity fake_broker fake_pal
                          iotc_json iotc_log_names iotc_log_compact unity)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src/core ${CMAKE_CURRENT_BINARY_DIR})
    target_compile_options(${name} PRIVATE ${IOTC_WARNINGS})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

iotc_unit_test(test_status)
iotc_unit_test(test_time)
iotc_unit_test(test_fake_pal)
iotc_unit_test(test_json_writer)
iotc_unit_test(test_json_reader)
iotc_unit_test(test_connect)
if(NOT IOTC_MQTT_V311)
    # The connect step against coreMQTT's MQTT_Connect() (D-14); the fuzz target's too.
    add_library(connack_same STATIC connack_same.c)
    target_link_libraries(connack_same PUBLIC fake_pal iotc_core)
    target_include_directories(connack_same PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
    target_compile_options(connack_same PRIVATE ${IOTC_WARNINGS})
    iotc_unit_test(test_connack_same)
    target_link_libraries(test_connack_same PRIVATE connack_same iotc_core iotc_transport_plain fake_identity fake_pal)
endif()
iotc_unit_test(test_session)
iotc_unit_test(test_resume)
iotc_unit_test(test_counters)
iotc_unit_test(test_limit)
iotc_unit_test(test_log)
iotc_unit_test(test_modules)
iotc_unit_test(test_profile)
iotc_unit_test(test_ref_commands)
target_link_libraries(test_ref_commands PRIVATE iotc_ref_commands)
iotc_unit_test(test_ref_io)
target_link_libraries(test_ref_io PRIVATE iotc_ref_commands)
iotc_unit_test(test_ref_limit)
target_link_libraries(test_ref_limit PRIVATE iotc_ref_commands)
iotc_unit_test(test_ref_maint)
target_link_libraries(test_ref_maint PRIVATE iotc_ref_commands fake_pal)
iotc_unit_test(test_ref_fetch)
target_link_libraries(test_ref_fetch PRIVATE iotc_ref_commands)
iotc_unit_test(test_ref_monitor)
target_link_libraries(test_ref_monitor PRIVATE iotc_ref_commands)
iotc_unit_test(test_reg)
target_sources(test_reg PRIVATE reg_fixture.c)
target_link_libraries(test_reg PRIVATE iotc_reg)
add_dependencies(test_reg api_vectors)
iotc_unit_test(test_cfg_simple)
target_sources(test_cfg_simple PRIVATE reg_fixture.c)
target_link_libraries(test_cfg_simple PRIVATE iotc_cfg_simple)
add_dependencies(test_cfg_simple api_vectors)
iotc_unit_test(test_recon)
target_link_libraries(test_recon PRIVATE iotc_recon iotc_reg iotc_health_recon)
# RCN-5: the module built beyond the client's receive buffer, which only
# its start can check. Its objects are under tests/, which
# scripts/coverage.py doesn't measure: the module is measured as built.
add_library(iotc_recon_variant STATIC ${PROJECT_SOURCE_DIR}/src/recon/recon.c ${PROJECT_SOURCE_DIR}/src/recon/recon_device.c
    ${PROJECT_SOURCE_DIR}/src/recon/recon_cbor.c ${PROJECT_SOURCE_DIR}/src/recon/recon_own.c
    ${PROJECT_SOURCE_DIR}/src/recon/recon_psa.c)
target_include_directories(iotc_recon_variant PUBLIC ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/include/iotc/recon
    ${PROJECT_SOURCE_DIR}/pal/include)
target_compile_definitions(iotc_recon_variant PUBLIC RECON_DOMAIN_BYTES=1024)
target_link_libraries(iotc_recon_variant PUBLIC iotc_reg tfpsacrypto)
target_compile_options(iotc_recon_variant PRIVATE ${IOTC_WARNINGS})
iotc_unit_test(test_recon_limits)
target_link_libraries(test_recon_limits PRIVATE iotc_recon_variant)
iotc_unit_test(test_health)
target_link_libraries(test_health PRIVATE iotc_health)
target_compile_definitions(test_health PRIVATE HEALTH_REPORTS="${CMAKE_CURRENT_BINARY_DIR}/health_reports.jsonl")
# Every report that test_health.c made, against the contract's schema.
add_test(NAME health_reports COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/check_health_reports.py
         ${CMAKE_CURRENT_BINARY_DIR}/health_reports.jsonl)
set_tests_properties(test_health PROPERTIES FIXTURES_SETUP health_reports)
set_tests_properties(health_reports PROPERTIES FIXTURES_REQUIRED health_reports)
# Its calls from other tasks (48.3), on real threads: the module alone, on
# a client that the test plays. Not under the thread sanitizer, which can't
# start in the container: it needs the addresses not to be random.
add_library(played_client STATIC played_client.c)
target_compile_definitions(played_client PRIVATE _GNU_SOURCE)
target_link_libraries(played_client PUBLIC iotc_health unity pthread)
target_compile_options(played_client PRIVATE ${IOTC_WARNINGS})
add_executable(test_health_threads test_health_threads.c)
target_compile_definitions(test_health_threads PRIVATE _GNU_SOURCE)
target_compile_options(test_health_threads PRIVATE ${IOTC_WARNINGS})
target_link_libraries(test_health_threads PRIVATE played_client)
add_test(NAME test_health_threads COMMAND test_health_threads)
# The connection's and the modem's parts (49), on the same played client;
# and the example driver, against a simulated modem that knows the truth.
foreach(name test_health_modem test_ref_modem)
    add_executable(${name} ${name}.c)
    target_compile_definitions(${name} PRIVATE HEALTH_REPORTS="${CMAKE_CURRENT_BINARY_DIR}/${name}.jsonl")
    target_compile_options(${name} PRIVATE ${IOTC_WARNINGS})
    target_link_libraries(${name} PRIVATE played_client)
    add_test(NAME ${name} COMMAND ${name})
    add_test(NAME ${name}_reports COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/check_health_reports.py
             ${CMAKE_CURRENT_BINARY_DIR}/${name}.jsonl)
    set_tests_properties(${name} PROPERTIES FIXTURES_SETUP ${name})
    set_tests_properties(${name}_reports PROPERTIES FIXTURES_REQUIRED ${name})
endforeach()
target_link_libraries(test_ref_modem PRIVATE iotc_ref_modem)
# The FreeRTOS PAL's count of TCP segments (pal/freertos/segments.h), which
# has no FreeRTOS in it.
add_executable(test_segments test_segments.c ${PROJECT_SOURCE_DIR}/pal/freertos/segments.c)
target_include_directories(test_segments PRIVATE ${PROJECT_SOURCE_DIR}/pal/freertos)
target_compile_options(test_segments PRIVATE ${IOTC_WARNINGS})
target_link_libraries(test_segments PRIVATE unity)
add_test(NAME test_segments COMMAND test_segments)
iotc_unit_test(test_store_lfs)
target_sources(test_store_lfs PRIVATE sim_flash.c)
target_link_libraries(test_store_lfs PRIVATE iotc_store_lfs)
# The store again, with LittleFS, under the address and undefined
# behaviour sanitizers: a pointer kept past its object (LittleFS keeps
# several) fails here, where the plain build may pass by luck.
add_executable(test_store_lfs_san test_store_lfs.c sim_flash.c ${PROJECT_SOURCE_DIR}/pal/common/iotc_store_lfs.c
    ${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs.c ${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs_util.c)
target_include_directories(test_store_lfs_san PRIVATE ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/pal/include
    ${PROJECT_SOURCE_DIR}/third_party/littlefs)
target_compile_definitions(test_store_lfs_san PRIVATE LFS_NO_MALLOC LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR ROUNDS=3)
target_compile_options(test_store_lfs_san PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all
    -fno-omit-frame-pointer)
set_source_files_properties(${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs.c
    ${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs_util.c PROPERTIES COMPILE_OPTIONS -O1)   # most of its time
target_link_options(test_store_lfs_san PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_store_lfs_san PRIVATE unity)
add_test(NAME test_store_lfs_san COMMAND test_store_lfs_san)
target_compile_definitions(test_log PRIVATE LOG_SAMPLES="${PROJECT_SOURCE_DIR}/tests/log/compact.txt"
                          LOG_DECODED="${PROJECT_SOURCE_DIR}/tests/log/decoded.jsonl")
target_link_libraries(test_log PRIVATE iotc_log_json)
target_include_directories(test_log PRIVATE ${PROJECT_SOURCE_DIR}/include/iotc/recon)   # iotc_recon.h's enums only

# The identity on SoftHSM2 tokens, made before the tests run.
add_test(NAME identity_tokens
         COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../identity/make_tokens.py
                 ${CMAKE_CURRENT_BINARY_DIR}/tokens)
set_tests_properties(identity_tokens PROPERTIES FIXTURES_SETUP tokens)
add_executable(test_identity test_identity.c)
target_link_libraries(test_identity PRIVATE fixture iotc_core iotc_identity iotc_transport_plain fake_broker fake_pal
                      iotc_json iotc_log_names unity)
target_include_directories(test_identity PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_compile_options(test_identity PRIVATE ${IOTC_WARNINGS})
add_test(NAME test_identity COMMAND test_identity)
# RESOURCE_LOCK: two processes at once in SoftHSM's token directory fail now and then.
set_tests_properties(test_identity PROPERTIES FIXTURES_REQUIRED tokens RESOURCE_LOCK softhsm ENVIRONMENT
    "SOFTHSM2_CONF=${CMAKE_CURRENT_BINARY_DIR}/tokens/softhsm2.conf;IOTC_TEST_PKCS11=/usr/lib/softhsm/libsofthsm2.so")

# The software token for a device without a secure element
# (pal/freertos/token), as a library to load, with make_tokens.py's areas:
# the same tokens as SoftHSM's, each with a key made on the host. It uses
# the PSA of the program that loads it, as it does on the device, so the
# programs export their symbols.
set(TOKEN ${PROJECT_SOURCE_DIR}/pal/freertos/token)
add_library(iotc_token MODULE ${TOKEN}/token.c ${TOKEN}/function_list.c ${PROJECT_SOURCE_DIR}/pal/freertos/area.c)
target_include_directories(iotc_token PRIVATE ${TOKEN} ${PROJECT_SOURCE_DIR}/pal/freertos)
target_include_directories(iotc_token SYSTEM PRIVATE ${P11KIT_INCLUDE_DIRS})
target_link_libraries(iotc_token PRIVATE $<COMPILE_ONLY:tfpsacrypto>)
target_compile_definitions(iotc_token PRIVATE IOTC_TOKEN_FILES IOTC_TOKEN_SLOTS=16)
target_compile_options(iotc_token PRIVATE ${IOTC_WARNINGS})
set_target_properties(test_identity PROPERTIES ENABLE_EXPORTS ON)
# The token's own promises, its sources linked in.
add_executable(test_token test_token.c ${TOKEN}/token.c ${TOKEN}/function_list.c ${PROJECT_SOURCE_DIR}/pal/freertos/area.c)
target_include_directories(test_token PRIVATE ${TOKEN} ${PROJECT_SOURCE_DIR}/pal/freertos)
target_include_directories(test_token SYSTEM PRIVATE ${P11KIT_INCLUDE_DIRS})
target_link_libraries(test_token PRIVATE iotc_crypto iotc_core unity)
target_compile_definitions(test_token PRIVATE IOTC_TOKEN_FILES IOTC_TOKEN_SLOTS=16)
target_compile_options(test_token PRIVATE ${IOTC_WARNINGS})
add_test(NAME test_token COMMAND test_token)
set_tests_properties(test_token PROPERTIES FIXTURES_REQUIRED tokens ENVIRONMENT
    "IOTC_TOKEN_AREAS=${CMAKE_CURRENT_BINARY_DIR}/tokens/areas")
add_test(NAME test_identity_token COMMAND test_identity)
set_tests_properties(test_identity_token PROPERTIES FIXTURES_REQUIRED tokens ENVIRONMENT
    "IOTC_TEST_PKCS11=$<TARGET_FILE:iotc_token>;IOTC_TOKEN_AREAS=${CMAKE_CURRENT_BINARY_DIR}/tokens/areas")

# The TLS transport against a server in the same process, on the same
# tokens, and the server's certificates beside them.
add_library(tls_server STATIC tls_server.c)
target_link_libraries(tls_server PUBLIC fake_pal iotc_crypto unity)
target_compile_options(tls_server PRIVATE ${IOTC_WARNINGS})
add_executable(test_tls test_tls.c p11_watch.c)
target_link_libraries(test_tls PRIVATE fixture tls_server iotc_core iotc_tls fake_broker fake_pal
                      iotc_json iotc_log_names unity)
target_include_directories(test_tls PRIVATE ${PROJECT_SOURCE_DIR}/src/core ${PROJECT_SOURCE_DIR}/src/tls)
target_include_directories(test_tls SYSTEM PRIVATE ${P11KIT_INCLUDE_DIRS})
target_compile_definitions(test_tls PRIVATE IOTC_BUILD_TIME=${IOTC_BUILD_TIME})
target_compile_options(test_tls PRIVATE ${IOTC_WARNINGS})
add_test(NAME test_tls COMMAND test_tls)
set_tests_properties(test_tls PROPERTIES FIXTURES_REQUIRED tokens RESOURCE_LOCK softhsm ENVIRONMENT
    "SOFTHSM2_CONF=${CMAKE_CURRENT_BINARY_DIR}/tokens/softhsm2.conf;IOTC_TEST_PKCS11=/usr/lib/softhsm/libsofthsm2.so;IOTC_TEST_TOKENS=${CMAKE_CURRENT_BINARY_DIR}/tokens")
set_target_properties(test_tls PROPERTIES ENABLE_EXPORTS ON)
add_test(NAME test_tls_token COMMAND test_tls)
set_tests_properties(test_tls_token PROPERTIES FIXTURES_REQUIRED tokens ENVIRONMENT
    "IOTC_TEST_PKCS11=$<TARGET_FILE:iotc_token>;IOTC_TOKEN_AREAS=${CMAKE_CURRENT_BINARY_DIR}/tokens/areas;IOTC_TEST_TOKENS=${CMAKE_CURRENT_BINARY_DIR}/tokens")

# The Linux PAL over loopback.
add_executable(test_pal_linux test_pal_linux.c)
target_link_libraries(test_pal_linux PRIVATE iotc_pal_linux unity)
target_compile_options(test_pal_linux PRIVATE ${IOTC_WARNINGS})
add_test(NAME test_pal_linux COMMAND test_pal_linux)
set_tests_properties(test_pal_linux PROPERTIES ENVIRONMENT "IOTC_TEST_PKCS11=/usr/lib/softhsm/libsofthsm2.so")

# Mbed TLS as the build configures it (src/tls/config).
add_executable(test_tls_config test_tls_config.c)
target_link_libraries(test_tls_config PRIVATE iotc_crypto unity)
target_compile_options(test_tls_config PRIVATE ${IOTC_WARNINGS})
add_test(NAME test_tls_config COMMAND test_tls_config)

# The contract's examples as C test vectors (D-17): regenerated whenever
# asyncapi.yaml or asyncapi-simple.yaml changes.
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/api_vectors.h
    COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/api/gen_test_vectors.py ${CMAKE_CURRENT_BINARY_DIR}/api_vectors.h
    DEPENDS ${PROJECT_SOURCE_DIR}/api/asyncapi.yaml ${PROJECT_SOURCE_DIR}/api/asyncapi-simple.yaml
            ${PROJECT_SOURCE_DIR}/api/gen_test_vectors.py
    COMMENT "Test vectors from api/asyncapi.yaml and api/asyncapi-simple.yaml")
add_custom_target(api_vectors DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/api_vectors.h)
iotc_unit_test(test_json_vectors)
add_dependencies(test_json_vectors api_vectors)

# Every public header compiles on its own, at CODE-1's warnings: one file
# per header that includes only it.
file(GLOB IOTC_PUBLIC_HEADERS RELATIVE ${PROJECT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/include/iotc/*.h ${PROJECT_SOURCE_DIR}/pal/include/*.h)
set(header_checks)
foreach(header ${IOTC_PUBLIC_HEADERS})
    get_filename_component(stem ${header} NAME_WE)
    set(file ${CMAKE_CURRENT_BINARY_DIR}/header_check_${stem}.c)
    # Not WRITE: that makes the file new, and built again, each time CMake runs.
    file(CONFIGURE OUTPUT ${file} CONTENT "#include \"${PROJECT_SOURCE_DIR}/${header}\"\nint header_check_${stem}(void);\nint header_check_${stem}(void) { return 0; }\n")
    list(APPEND header_checks ${file})
endforeach()
add_library(header_checks OBJECT ${header_checks})
target_include_directories(header_checks PRIVATE ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/pal/include)
target_link_libraries(header_checks PRIVATE coremqtt littlefs)
target_compile_options(header_checks PRIVATE ${IOTC_WARNINGS})

# The forwarder's local leg, on bytes alone (api-design.md, section 18.4).
if(IOTC_FWD)
    add_executable(test_local_leg test_local_leg.c)
    target_link_libraries(test_local_leg PRIVATE iotc_fwd unity)
    target_include_directories(test_local_leg PRIVATE ${PROJECT_SOURCE_DIR}/src/fwd)
    target_compile_options(test_local_leg PRIVATE ${IOTC_WARNINGS})
    add_test(NAME test_local_leg COMMAND test_local_leg)

    add_executable(test_rules test_rules.c)
    target_link_libraries(test_rules PRIVATE iotc_fwd unity)
    target_include_directories(test_rules PRIVATE ${PROJECT_SOURCE_DIR}/src/fwd)
    target_compile_options(test_rules PRIVATE ${IOTC_WARNINGS})
    add_test(NAME test_rules COMMAND test_rules)

    # The module whole: the cloud through the fixture, the local broker
    # through a fake transport.
    iotc_unit_test(test_fwd)
    target_link_libraries(test_fwd PRIVATE iotc_fwd)
    target_include_directories(test_fwd PRIVATE ${PROJECT_SOURCE_DIR}/src/fwd)   # the leg's sizes

    # Its Linux part: the local file and the local socket.
    add_executable(test_fwd_linux test_fwd_linux.c)
    target_link_libraries(test_fwd_linux PRIVATE iotc_fwd unity)
    target_compile_options(test_fwd_linux PRIVATE ${IOTC_WARNINGS})
    add_test(NAME test_fwd_linux COMMAND test_fwd_linux)
endif()

# The device's side of reconciliation on its own, with fake hooks.
add_executable(test_recon_device test_recon_device.c)
target_link_libraries(test_recon_device PRIVATE iotc_recon unity)
target_compile_options(test_recon_device PRIVATE ${IOTC_WARNINGS})
add_test(NAME test_recon_device COMMAND test_recon_device)

add_executable(test_recon_cbor test_recon_cbor.c)
target_link_libraries(test_recon_cbor PRIVATE iotc_recon unity)
target_compile_options(test_recon_cbor PRIVATE ${IOTC_WARNINGS})
add_test(NAME test_recon_cbor COMMAND test_recon_cbor)
if(TARGET iotc_update_rules)
    iotc_unit_test(test_update_rules)
    target_link_libraries(test_update_rules PRIVATE iotc_update_rules)
    iotc_unit_test(test_ref_update)
    target_link_libraries(test_ref_update PRIVATE iotc_update_rules)
    target_compile_definitions(test_ref_update PRIVATE _GNU_SOURCE)
    iotc_unit_test(test_small_file)
    target_link_libraries(test_small_file PRIVATE iotc_update_rules)
    target_compile_definitions(test_small_file PRIVATE _GNU_SOURCE)
    iotc_unit_test(test_ref_site)
    target_link_libraries(test_ref_site PRIVATE iotc_ref_site iotc_recon)
    target_compile_definitions(test_ref_site PRIVATE _GNU_SOURCE)
endif()
