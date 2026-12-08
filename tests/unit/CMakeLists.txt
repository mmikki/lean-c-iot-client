# Unit tests on the host (TEST-1), with Unity and a fake PAL.
if(NOT EXISTS ${THIRD}/unity/src/unity.c)
    message(FATAL_ERROR "Unity is missing: run scripts/fetch.sh")
endif()

add_library(unity STATIC ${THIRD}/unity/src/unity.c)
target_include_directories(unity PUBLIC ${THIRD}/unity/src)

add_library(fake_pal STATIC fake_pal.c)
target_link_libraries(fake_pal PUBLIC iotc_core)
target_include_directories(fake_pal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(fake_pal PRIVATE ${IOTC_WARNINGS})

# One executable per test file, named after it.
function(iotc_unit_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE iotc_core fake_pal unity)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
    target_compile_options(${name} PRIVATE ${IOTC_WARNINGS})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

iotc_unit_test(test_status)
iotc_unit_test(test_time)
iotc_unit_test(test_fake_pal)

# Every public header compiles on its own, at CODE-1's warnings: one file
# per header that includes only it.
file(GLOB IOTC_PUBLIC_HEADERS RELATIVE ${PROJECT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/include/iotc/*.h ${PROJECT_SOURCE_DIR}/pal/include/*.h)
set(header_checks)
foreach(header ${IOTC_PUBLIC_HEADERS})
    get_filename_component(stem ${header} NAME_WE)
    set(file ${CMAKE_CURRENT_BINARY_DIR}/header_check_${stem}.c)
    file(WRITE ${file} "#include \"${PROJECT_SOURCE_DIR}/${header}\"\nint header_check_${stem}(void);\nint header_check_${stem}(void) { return 0; }\n")
    list(APPEND header_checks ${file})
endforeach()
add_library(header_checks OBJECT ${header_checks})
target_include_directories(header_checks PRIVATE ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/pal/include)
target_compile_options(header_checks PRIVATE ${IOTC_WARNINGS})
