#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Starts the serial command line (type `help`) on the UART port, and on the
// native USB port when that port isn't the gamepad. Call after output_start().
void serial_cli_start(void);

#ifdef __cplusplus
}
#endif
