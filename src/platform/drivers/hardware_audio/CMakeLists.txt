simple_drivers_library(hardware_audio)
target_link_libraries(
        hardware_audio INTERFACE
        hardware_icu
        hardware_sctrl
        platform_cpu
)
target_sources(
        hardware_audio INTERFACE
        audio.c
)
