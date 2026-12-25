simple_drivers_library(hardware_deep_sleep)
target_link_libraries(
        hardware_deep_sleep INTERFACE
        hardware_gpio
        hardware_icu
        hardware_sctrl
        hardware_wdt
        platform_cpu
)
target_sources(
        hardware_deep_sleep INTERFACE
        deep_sleep.c
)
