simple_drivers_library(hardware_saradc)
target_link_libraries(
        hardware_saradc INTERFACE
        hardware_icu
        platform_cpu
)
target_sources(
        hardware_saradc INTERFACE
        saradc.c
)
