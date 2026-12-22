# The sample IoT application and its demo program.
tornwrite_add_module(sample_iot
    SOURCES src/sample_iot.c
    DEPENDS flashkv
)

add_executable(sample_iot_demo src/sample_iot_main.c)
target_link_libraries(sample_iot_demo PRIVATE sample_iot flashkv_kv flashsim)
tornwrite_enable_warnings(sample_iot_demo)
