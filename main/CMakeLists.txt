idf_component_register(
    SRCS
        "app_main.c"
        "pipeline.c"
        "settings.c"
        "remap/remap.c"
        "remap/names.c"
        "remap/profiles.c"
        "input/link.c"
        "input/probe.c"
        "input/link_ble_gamepad.c"
        "input/hid_parse.c"
        "input/link_frame.c"
        "input/frame_proto.c"
        "input/link_coradio.c"
        "input/coradio_proto.c"
        "input/link_test.c"
        "output/output.c"
        "output/hid_report.c"
        "output/dualsense.c"
        "output/out_usb_hid.c"
        "output/out_usb_xinput.c"
        "output/out_ble_hid.c"
        "ble/ble_core.c"
        "ble/gattc_sync.c"
        "config/config_mode.c"
        "config/web_api.c"
        "config/dns_hijack.c"
        "config/serial_cli.c"
        "util/latency.c"
        "util/status_led.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        bt
        console
        esp_coex
        esp_driver_gpio
        esp_driver_rmt
        esp_driver_uart
        esp_driver_usb_serial_jtag
        esp_event
        esp_http_server
        esp_netif
        esp_timer
        esp_wifi
        lwip
        nvs_flash
    EMBED_TXTFILES
        "../web/index.html"
        "../web/app.js"
        "../web/style.css"
)

# The remap engine runs on every input packet: keep it fast even in debug builds.
set_source_files_properties("remap/remap.c" "input/hid_parse.c" "output/dualsense.c" "input/frame_proto.c"
    PROPERTIES COMPILE_OPTIONS "-O2")
