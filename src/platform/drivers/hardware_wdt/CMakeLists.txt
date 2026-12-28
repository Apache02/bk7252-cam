simple_drivers_library(hardware_wdt)
target_link_libraries(
        hardware_wdt INTERFACE
        hardware_icu
        hardware_gpio
        platform_cpu
        board_config
)
target_sources(
        hardware_wdt INTERFACE
        wdt.c
)
