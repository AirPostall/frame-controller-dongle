// Serial console: type `help` for the command list. It reads the board's
// UART port (115200 baud), and also the native USB port whenever that port
// isn't the gamepad (probe mode and the Bluetooth outputs). Profile commands
// use the same lines as the profile files, e.g.
//   bind a pad.b
//   shift bind dpad_up action.profile_next
//   stick right to=dpad
//   trigger l_trigger threshold=80 press=pad.lt_button
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "config/config_mode.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_console.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "input/link.h"
#include "output/output.h"
#include "pipeline.h"
#include "remap/profiles.h"
#include "remap/remap.h"
#include "sdkconfig.h"
#include "config/serial_cli.h"
#include "settings.h"

static const char *TAG = "cli";

static void join_args(int argc, char **argv, int from, char *out, size_t len)
{
    size_t p = 0;
    out[0] = '\0';
    for (int i = from; i < argc && p < len - 1; i++) {
        p += (size_t)snprintf(out + p, len - p, "%s%s", i > from ? " " : "", argv[i]);
    }
}

static bool uses_keys(void)
{
    // True if the active profile binds any key.* target.
    static remap_profile_t p;
    uint32_t v;
    if (!profiles_try_copy_active(&p, &v)) return false;
    for (int l = 0; l < REMAP_LAYERS; l++) {
        for (int b = 0; b < IN_BUTTON_COUNT; b++) {
            for (int t = 0; t < REMAP_MAX_TARGETS; t++) {
                if (p.layer[l].button[b].t[t].kind == TGT_KEY) return true;
            }
        }
        for (int t = 0; t < TRIG_SRC_COUNT; t++) {
            if (p.layer[l].trigger[t].press[0].kind == TGT_KEY || p.layer[l].trigger[t].press[1].kind == TGT_KEY) {
                return true;
            }
        }
    }
    return false;
}

// ---- profile edit lines: bind / stick / trigger / shift / name ----

static int cmd_line(int argc, char **argv)
{
    char line[256];
    join_args(argc, argv, 0, line, sizeof(line));
    char err[128];
    if (profiles_apply_line(line, err, sizeof(err)) != 0) {
        printf("error: %s\n", err);
        return 1;
    }
    printf("ok (profile %d, live now)\n", profiles_active_index());
    if (strstr(line, "key.") && !output_mode_has_keyboard(settings_get()->output_mode) && uses_keys()) {
        printf("note: this output mode has no keyboard, so key.* targets do nothing.\n");
    } else if (!settings_get()->keyboard && strstr(line, "key.") && uses_keys()) {
        printf("note: keyboard output is off, so key.* targets do nothing. `set keyboard 1` turns it on (restarts).\n");
    }
    return 0;
}

// ---- status ----

static void print_latency(const char *what, const latency_t *l)
{
    printf("  %-34s n=%lu avg %lu us, p50 %lu us, p99 %lu us, max %lu us\n", what, (unsigned long)l->count,
           (unsigned long)latency_avg(l), (unsigned long)latency_percentile(l, 50),
           (unsigned long)latency_percentile(l, 99), (unsigned long)l->max_us);
}

static void print_host_latency(void)
{
    if (output_is_bluetooth()) {
        printf("  %-34s not measured over Bluetooth\n", "report handed over -> host took it:");
    } else {
        print_latency("report handed over -> host took it:", output_host_latency());
    }
}

static int cmd_status(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    char buf[200];
    const settings_t *s = settings_get();
    printf("Frame Dongle %s, up %llds\n", DONGLE_FW_VERSION, (long long)(esp_timer_get_time() / 1000000));
    link_status(buf, sizeof(buf));
    printf("  controllers: %s\n", buf);
    output_status(buf, sizeof(buf));
    printf("  output:      %s\n", buf);
    char hist[320];
    if (output_history(hist, sizeof(hist))) {
        printf("  last host:   %s\n", hist);
    }
    char name[REMAP_NAME_LEN];
    printf("  profile:     %d \"%s\"\n", profiles_active_index(),
           profiles_slot_name(profiles_active_index(), name, sizeof(name)) ? name : "?");
    printf("  keyboard:    %s\n", s->keyboard ? "on" : "off");
    printf("  hotspot:     %s (\"%s\", %d connected)\n", config_mode_active() ? "on" : "off", s->ap_ssid,
           config_mode_clients());
    printf("  inputs:      %lu/s, %lu total\n", (unsigned long)pipeline_input_rate(),
           (unsigned long)pipeline_input_count());
    print_latency("packet in -> report handed over:", pipeline_latency());
    print_host_latency();
    return 0;
}

static int cmd_stats(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "reset")) {
        pipeline_reset_stats();
        printf("statistics reset\n");
        return 0;
    }
    const latency_t *l = pipeline_latency();
    print_latency("packet in -> report handed over:", l);
    print_host_latency();
    printf("  histogram (packet in -> handed over):\n");
    for (int i = 0; i < LAT_BUCKETS; i++) {
        if (!l->hist[i]) continue;
        printf("    %5d-%5d us: %lu\n", i * LAT_BUCKET_US, (i + 1) * LAT_BUCKET_US, (unsigned long)l->hist[i]);
    }
    return 0;
}

static int cmd_live(int argc, char **argv)
{
    const int secs = argc > 1 ? atoi(argv[1]) : 5;
    const int64_t end = esp_timer_get_time() + (int64_t)(secs > 0 ? secs : 5) * 1000000;
    while (esp_timer_get_time() < end) {
        input_state_t in;
        pad_state_t out;
        pipeline_snapshot(&in, &out);
        printf("in: btn %08lx L(%6d,%6d) R(%6d,%6d) T(%5d,%5d) G(%5d,%5d) | out: btn %07lx L(%6d,%6d) "
               "R(%6d,%6d) T(%5d,%5d)\n",
               (unsigned long)in.buttons, in.axis[IN_AX_LX], in.axis[IN_AX_LY], in.axis[IN_AX_RX], in.axis[IN_AX_RY],
               in.axis[IN_AX_LT], in.axis[IN_AX_RT], in.axis[IN_AX_L_GRIP], in.axis[IN_AX_R_GRIP],
               (unsigned long)out.buttons, out.axis[PAD_AX_LX], out.axis[PAD_AX_LY], out.axis[PAD_AX_RX],
               out.axis[PAD_AX_RY], out.axis[PAD_AX_LT], out.axis[PAD_AX_RT]);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    return 0;
}

// ---- settings ----

static void reboot_note(void)
{
    printf("saved; restarting to apply...\n");
    app_request_reboot(300);
}

static int set_and_save(const char *key, const char *value)
{
    settings_t s = *settings_get();
    bool reboot = false;
    char err[96];
    if (settings_set_kv(&s, key, value, &reboot, err, sizeof(err)) != 0) {
        printf("error: %s\n", err);
        return 1;
    }
    settings_save(&s);
    if (reboot) {
        reboot_note();
    } else {
        printf("saved\n");
    }
    return 0;
}

static int cmd_link(int argc, char **argv)
{
    if (argc < 2) {
        printf("link: %s (choices: probe, ble_gamepad, frame, coradio, test)\n", link_kind_name(settings_get()->link));
        return 0;
    }
    return set_and_save("link", argv[1]);
}

static int cmd_output(int argc, char **argv)
{
    if (argc < 2) {
        printf("output: %s (choices: usb_hid, usb_xinput, ble_hid, usb_dualsense, ble_dualsense)\n",
               output_mode_name(settings_get()->output_mode));
        return 0;
    }
    return set_and_save("output", argv[1]);
}

static int cmd_set(int argc, char **argv)
{
    if (argc < 3) {
        char buf[400];
        settings_to_text(settings_get(), buf, sizeof(buf));
        printf("%s(change with: set <key> <value>; keys: output, link, keyboard, ap_ssid, ap_pass, ap_timeout_min)\n",
               buf);
        return 0;
    }
    char value[80];
    join_args(argc, argv, 2, value, sizeof(value));
    return set_and_save(argv[1], value);
}

// ---- profiles ----

// Slots are numbered 1-8 here, like on the web page and the LED blinks.
static int slot_arg(const char *s)
{
    return atoi(s) - 1;
}

static int cmd_profile(int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "list";
    const int n = argc > 2 ? slot_arg(argv[2]) : profiles_active_index();
    char name[REMAP_NAME_LEN];
    if (!strcmp(sub, "list")) {
        for (int i = 0; i < PROFILE_SLOTS; i++) {
            if (profiles_slot_name(i, name, sizeof(name))) {
                printf("%c %d  %s\n", i == profiles_active_index() ? '*' : ' ', i + 1, name);
            }
        }
        return 0;
    }
    if (!strcmp(sub, "show") || !strcmp(sub, "export")) {
        char *buf = malloc(PROFILE_TEXT_MAX);
        if (!buf) return 1;
        const int len = profiles_get_text(n, buf, PROFILE_TEXT_MAX);
        if (len < 0) printf("slot %d is empty\n", n + 1);
        else printf("%s", buf);
        free(buf);
        return 0;
    }
    if (!strcmp(sub, "use")) {
        if (profiles_use(n) != 0) {
            printf("slot %d is empty\n", n + 1);
            return 1;
        }
        printf("profile %d active\n", n + 1);
        return 0;
    }
    if (!strcmp(sub, "new") || !strcmp(sub, "reset")) {
        if (argc < 3 || profiles_reset(n) != 0) {
            printf("usage: profile %s <slot 1-%d> [name]\n", sub, PROFILE_SLOTS);
            return 1;
        }
        if (argc > 3) {
            char nm[64];
            join_args(argc, argv, 3, nm, sizeof(nm));
            profiles_rename(n, nm);
        }
        printf("slot %d now has the default bindings\n", n + 1);
        return 0;
    }
    if (!strcmp(sub, "copy")) {
        if (argc < 4 || profiles_copy(slot_arg(argv[2]), slot_arg(argv[3])) != 0) {
            printf("usage: profile copy <from> <to>   (slots 1-%d)\n", PROFILE_SLOTS);
            return 1;
        }
        printf("copied\n");
        return 0;
    }
    if (!strcmp(sub, "rename")) {
        if (argc < 4) {
            printf("usage: profile rename <slot> <name>\n");
            return 1;
        }
        char nm[64];
        join_args(argc, argv, 3, nm, sizeof(nm));
        return profiles_rename(n, nm) == 0 ? 0 : 1;
    }
    if (!strcmp(sub, "delete")) {
        if (argc < 3 || profiles_delete(n) != 0) {
            printf("cannot delete: give a slot that is not active and not the last one\n");
            return 1;
        }
        printf("deleted\n");
        return 0;
    }
    printf("usage: profile [list | show [n] | use n | new n [name] | copy a b | rename n name | reset n | delete n]"
           "  (slots 1-%d)\n", PROFILE_SLOTS);
    return 1;
}

static int cmd_targets(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    char name[32];
    printf("inputs:");
    for (int i = 0; i < IN_BUTTON_COUNT; i++) printf(" %s", input_button_name(i));
    printf("\nsticks: left right   triggers: l_trigger r_trigger l_grip r_grip\ntargets:");
    for (int i = 0; remap_target_name_at(i, name, sizeof(name)); i++) {
        printf("%s%s", (i % 8) ? " " : "\n  ", name);
    }
    printf("\n");
    return 0;
}

// ---- radio and system ----

static int cmd_wifi(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "on")) return config_mode_start() == ESP_OK ? 0 : 1;
    if (argc > 1 && !strcmp(argv[1], "off")) {
        config_mode_stop();
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "ssid")) return set_and_save("ap_ssid", argv[2]);
    if (argc > 2 && !strcmp(argv[1], "pass")) return set_and_save("ap_pass", argv[2]);
    printf("hotspot %s. usage: wifi on | off | ssid <name> | pass <password>\n",
           config_mode_active() ? "on" : "off");
    return 0;
}

static int cmd_scan(int argc, char **argv)
{
    if (link_active() != LINK_PROBE) {
        printf("scan works in probe mode: `link probe`\n");
        return 1;
    }
    probe_print_devices(argc > 1 ? atoi(argv[1]) : 30);
    return 0;
}

static int cmd_explore(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: explore <aa:bb:cc:dd:ee:ff[/r]> [listen seconds, default 20] [pair]\n");
        return 1;
    }
    int listen_s = 20;
    bool pair = false;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "pair") == 0) pair = true;
        else listen_s = atoi(argv[i]);
    }
    return probe_explore(argv[1], listen_s, pair) == 0 ? 0 : 1;
}

static int cmd_capture(int argc, char **argv)
{
    if (argc < 3 || (strcmp(argv[1], "left") != 0 && strcmp(argv[1], "right") != 0)) {
        printf("usage: capture <left|right> <aa:bb:cc:dd:ee:ff[/r]> [pair]\n");
        return 1;
    }
    const bool pair = argc > 3 && strcmp(argv[3], "pair") == 0;
    return probe_capture(strcmp(argv[1], "right") == 0, argv[2], pair) == 0 ? 0 : 1;
}

static int cmd_pair(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (link_active() != LINK_BLE_GAMEPAD) {
        printf("pair is for the stand-in gamepad link: `link ble_gamepad`\n");
        return 1;
    }
    ble_gamepad_pair_new();
    return 0;
}

static int cmd_frame(int argc, char **argv)
{
    if (argc < 2) {
        frame_print_status();
        return 0;
    }
    const char *sub = argv[1];
    if (!strcmp(sub, "live")) {
        frame_print_live(argc > 2 ? atoi(argv[2]) : 5);
        return 0;
    }
    if ((!strcmp(sub, "left") || !strcmp(sub, "right")) && argc > 2) {
        return frame_set_addr(!strcmp(sub, "right"), argv[2]) == 0 ? 0 : 1;
    }
    if (!strcmp(sub, "swap")) {
        frame_swap();
        return 0;
    }
    if (!strcmp(sub, "forget")) {
        if (frame_set_addr(0, "none") != 0) return 1;
        frame_set_addr(1, "none");
        return 0;
    }
    printf("usage: frame [live [seconds] | left <address|none> | right <address|none> | swap | forget]\n");
    return 1;
}

static int cmd_coradio(int argc, char **argv)
{
    if (argc < 3 || strcmp(argv[1], "raw") != 0) {
        printf("usage: coradio raw on|off\n");
        return 1;
    }
    coradio_set_raw(!strcmp(argv[2], "on"));
    return 0;
}

static int cmd_reboot(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    app_request_reboot(100);
    return 0;
}

static int cmd_factory_reset(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "yes") != 0) {
        printf("erases settings, all profiles and Bluetooth pairings. Type `factory-reset yes` to do it.\n");
        return 1;
    }
    app_factory_reset();
    return 0;
}

static void reg(const char *name, const char *help, const char *hint, esp_console_cmd_func_t fn)
{
    const esp_console_cmd_t cmd = {.command = name, .help = help, .hint = hint, .func = fn};
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}

// ---- Typing on the native USB port ----
//
// ESP-IDF mirrors the log to the native USB port (its "secondary console")
// but only reads typing from the UART port. This task reads the native port
// too, so commands work from whichever port the monitor is on. Replies go to
// stdout, which reaches both ports.

#if CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG

#define USB_PROMPT "dongle> "

static void usb_run_line(char *line)
{
    while (*line == ' ') line++;
    if (!*line) {
        return;
    }
    int ret = 0;
    const esp_err_t err = esp_console_run(line, &ret);
    if (err == ESP_ERR_NOT_FOUND) {
        printf("Unrecognized command (type `help`)\n");
    } else if (err == ESP_OK && ret != 0) {
        printf("Command returned non-zero error code: 0x%x (%s)\n", ret, esp_err_to_name(ret));
    } else if (err != ESP_OK && err != ESP_ERR_INVALID_ARG) {
        printf("Internal error: %s\n", esp_err_to_name(err));
    }
}

static void usb_console_task(void *arg)
{
    (void)arg;
    static char line[256];
    size_t n = 0;
    uint8_t prev = 0;
    int esc = 0;   // 1 after ESC, 2 inside "ESC [": arrow keys and terminal replies are skipped
    for (;;) {
        uint8_t c;
        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) <= 0) {
            continue;
        }
        const uint8_t last = prev;
        prev = c;
        if (esc == 1) {
            esc = c == '[' ? 2 : 0;
            continue;
        }
        if (esc == 2) {
            if (c >= 0x40 && c <= 0x7E) esc = 0;
            continue;
        }
        if (c == 0x1B) {
            esc = 1;
        } else if (c == '\r' || c == '\n') {
            if (c == '\n' && last == '\r') {
                continue;   // the second half of CR LF
            }
            line[n] = '\0';
            n = 0;
            printf("\n");
            usb_run_line(line);
            printf(USB_PROMPT);
            fflush(stdout);
        } else if (c == 0x08 || c == 0x7F) {
            if (n > 0) {
                n--;
                printf("\b \b");
                fflush(stdout);
            }
        } else if (c >= 0x20 && n < sizeof(line) - 1) {
            line[n++] = (char)c;
            putchar(c);   // echo, so you see what you type
            fflush(stdout);
        }
    }
}

static void usb_console_start(void)
{
    // In the USB output modes the native port is the gamepad, not a serial port.
    const output_mode_t m = output_mode();
    if (output_enabled() && m != OUTPUT_BLE_HID && m != OUTPUT_BLE_DUALSENSE) {
        return;
    }
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.tx_buffer_size = 4096;   // room for bursts of log lines
    cfg.rx_buffer_size = 512;
    const esp_err_t err = usb_serial_jtag_driver_install(&cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "typing on the native USB port is off: %s", esp_err_to_name(err));
        return;
    }
    usb_serial_jtag_vfs_use_driver();   // the mirrored log now goes through the driver too
    if (xTaskCreate(usb_console_task, "usb_cli", 6144, NULL, 2, NULL) != pdPASS) {
        ESP_LOGW(TAG, "typing on the native USB port is off: no memory");
    }
}

#endif

void serial_cli_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t rc = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    rc.prompt = "dongle>";
    rc.max_cmdline_length = 256;
    rc.task_stack_size = 6144;
    rc.task_priority = 2;
    esp_err_t err;
#if CONFIG_ESP_CONSOLE_UART_DEFAULT || CONFIG_ESP_CONSOLE_UART_CUSTOM
    esp_console_dev_uart_config_t dev = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    err = esp_console_new_repl_uart(&dev, &rc, &repl);
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    err = esp_console_new_repl_usb_serial_jtag(&dev, &rc, &repl);
#else
    ESP_LOGW(TAG, "no console configured: use the web page");
    return;
#endif
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "console start failed: %s", esp_err_to_name(err));
        return;
    }
    esp_console_register_help_command();
    reg("status", "Show link, output, profile and latency", NULL, cmd_status);
    reg("stats", "Latency statistics and histogram", "[reset]", cmd_stats);
    reg("live", "Print input and output state for a few seconds", "[seconds]", cmd_live);
    reg("link", "Show or set the controller link (restarts)", "[probe|ble_gamepad|frame|coradio|test]", cmd_link);
    reg("output", "Show or set the output mode (restarts)", "[usb_hid|usb_xinput|ble_hid|usb_dualsense|ble_dualsense]",
        cmd_output);
    reg("set", "Show or change settings", "[<key> <value>]", cmd_set);
    reg("profile", "Manage the 8 keybind profiles", "[list|show|use|new|copy|rename|reset|delete] ...", cmd_profile);
    reg("bind", "Bind an input to up to 3 targets (live)", "<input> <target> [target] [target]", cmd_line);
    reg("stick", "Stick settings (live)", "<left|right> [to=..] [deadzone=..] [outer=..] [anti=..] [curve=..] ...",
        cmd_line);
    reg("trigger", "Trigger/grip settings (live)", "<l_trigger|r_trigger|l_grip|r_grip> [to=..] [threshold=..] ...",
        cmd_line);
    reg("shift", "Edit the shift layer (held left Steam button)", "bind|stick|trigger ...", cmd_line);
    reg("name", "Rename the active profile", "<name>", cmd_line);
    reg("targets", "List input names and every bind target", NULL, cmd_targets);
    reg("wifi", "Config hotspot", "on|off|ssid <name>|pass <password>", cmd_wifi);
    reg("scan", "Probe mode: list Bluetooth devices seen", "[max]", cmd_scan);
    reg("explore", "Probe mode: dump a device's services and notifications", "<address> [seconds] [pair]", cmd_explore);
    reg("capture", "Probe mode: guided capture of one controller, step by step", "<left|right> <address> [pair]",
        cmd_capture);
    reg("frame", "Frame controllers: status, live reports, which is left and right",
        "[live [s] | left <addr|none> | right <addr|none> | swap | forget]", cmd_frame);
    reg("pair", "Stand-in gamepad: forget it and pair a new one", NULL, cmd_pair);
    reg("coradio", "Co-radio: print raw radio packets", "raw on|off", cmd_coradio);
    reg("reboot", "Restart the dongle", NULL, cmd_reboot);
    reg("factory-reset", "Erase settings, profiles and pairings", "yes", cmd_factory_reset);
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
#if CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG
    usb_console_start();
#endif
}
