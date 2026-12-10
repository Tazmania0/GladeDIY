cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(glade_native)
target_include_directories(app PRIVATE src)
# Both hardware profiles share the application/protocol sources. Kconfig and
# devicetree select the actuator behavior and wiring; there is no second app fork.
target_sources(app PRIVATE src/main.c src/app/core.c src/app/controller.c
    src/app/actuator.c src/app/actuator_fsm.c
    src/app/settings_store.c src/app/battery.c src/board/board.c src/zigbee/zigbee_device.c src/zigbee/native_protocol.c)

if(CONFIG_GLADE_MAC_DIAGNOSTICS)
    # Debug observation only: --wrap forwards to the real SDK functions after
    # collecting counters. Production omits these hooks and their state entirely.
    target_sources(app PRIVATE src/zigbee/mac_diagnostics.c src/zigbee/mac_frame.c)
    target_link_options(zephyr_interface INTERFACE -Wl,--wrap=zb_trans_transmit -Wl,--wrap=zb_macll_transmitted_raw
                        -Wl,--wrap=zb_macll_transmit_failed)
endif()
