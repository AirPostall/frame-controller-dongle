# Steam Frame controller input map

Each hand sends its own notifications. A notification can contain multiple blocks, each with a one-byte tag, a one-byte payload length and then the payload. Byte 0 is the first payload byte after the length. Bit 0 is the least significant bit.

| Steam Frame control | Logged input location |
|---|---|
| Left D-pad Down click | `0x14` byte 0, bit 0 (button field bit 0) |
| Left D-pad Right click | `0x14` byte 0, bit 1 (button field bit 1) |
| Left D-pad Left click | `0x14` byte 0, bit 2 (button field bit 2) |
| Left D-pad Up click | `0x14` byte 0, bit 3 (button field bit 3) |
| Left bumper click | `0x14` byte 0, bit 5 (button field bit 5) |
| Left stick click | `0x14` byte 0, bit 6 (button field bit 6) |
| Left trigger touch flag (L2) | `0x14` byte 0, bit 7 (button field bit 7) |
| Left Steam click | `0x14` byte 1, bit 0 (button field bit 8) |
| Left View / Option click | `0x14` byte 1, bit 1 (button field bit 9) |
| Left stick X | `0x14` bytes 2–3, signed 16-bit little-endian |
| Left stick Y | `0x14` bytes 4–5, signed 16-bit little-endian |
| Left trigger squeeze / travel | `0x14` byte 7, unsigned 0–255 |
| Left ring-finger grip touch | `0x19` byte 0, whole-byte contact level |
| Left D-pad touch (shared) | `0x19` byte 1, whole-byte contact level |
| Left stick touch | `0x19` byte 2, whole-byte contact level |
| Left bumper touch | `0x19` byte 3, whole-byte contact level |
| Left View / Option touch | `0x19` byte 4, whole-byte contact level |
| Left Steam touch | `0x19` byte 5, whole-byte contact level |
| Left grab touch | `0x19` byte 6, whole-byte contact level |
| Left trigger touch level | `0x19` byte 7, whole-byte contact level |
| Left little-finger grip touch | `0x19` byte 8, whole-byte contact level |
| Left accelerometer X | `0x1E` bytes 0–2, signed 24-bit little-endian |
| Left accelerometer Y | `0x1E` bytes 3–5, signed 24-bit little-endian |
| Left accelerometer Z | `0x1E` bytes 6–8, signed 24-bit little-endian |
| Left gyroscope X | `0x1E` bytes 9–11, signed 24-bit little-endian |
| Left gyroscope Y | `0x1E` bytes 12–14, signed 24-bit little-endian |
| Left gyroscope Z | `0x1E` bytes 15–17, signed 24-bit little-endian |
| Left motion timestamp | `0x1E` bytes 18–21, unsigned 32-bit little-endian |
| Right A click | `0x14` byte 0, bit 0 (button field bit 0) |
| Right B click | `0x14` byte 0, bit 1 (button field bit 1) |
| Right X click | `0x14` byte 0, bit 2 (button field bit 2) |
| Right Y click | `0x14` byte 0, bit 3 (button field bit 3) |
| Right bumper click | `0x14` byte 0, bit 5 (button field bit 5) |
| Right stick click | `0x14` byte 0, bit 6 (button field bit 6) |
| Right trigger touch flag (R2) | `0x14` byte 0, bit 7 (button field bit 7) |
| Right Steam click | `0x14` byte 1, bit 0 (button field bit 8) |
| Right Menu / Option click | `0x14` byte 1, bit 1 (button field bit 9) |
| Right stick X | `0x14` bytes 2–3, signed 16-bit little-endian |
| Right stick Y | `0x14` bytes 4–5, signed 16-bit little-endian |
| Right trigger squeeze / travel | `0x14` byte 7, unsigned 0–255 |
| Right ring-finger grip touch | `0x19` byte 0, whole-byte contact level |
| Right stick touch | `0x19` byte 2, whole-byte contact level |
| Right bumper touch | `0x19` byte 3, whole-byte contact level |
| Right Menu / Option touch | `0x19` byte 4, whole-byte contact level |
| Right Steam touch | `0x19` byte 5, whole-byte contact level |
| Right grab touch | `0x19` byte 6, whole-byte contact level |
| Right trigger touch level | `0x19` byte 7, whole-byte contact level |
| Right little-finger grip touch | `0x19` byte 8, whole-byte contact level |
| Right A touch | `0x19` byte 10, whole-byte contact level |
| Right B touch | `0x19` byte 11, whole-byte contact level |
| Right X touch | `0x19` byte 12, whole-byte contact level |
| Right Y touch | `0x19` byte 13, whole-byte contact level |
| Right accelerometer X | `0x1E` bytes 0–2, signed 24-bit little-endian |
| Right accelerometer Y | `0x1E` bytes 3–5, signed 24-bit little-endian |
| Right accelerometer Z | `0x1E` bytes 6–8, signed 24-bit little-endian |
| Right gyroscope X | `0x1E` bytes 9–11, signed 24-bit little-endian |
| Right gyroscope Y | `0x1E` bytes 12–14, signed 24-bit little-endian |
| Right gyroscope Z | `0x1E` bytes 15–17, signed 24-bit little-endian |
| Right motion timestamp | `0x1E` bytes 18–21, unsigned 32-bit little-endian |

A trigger has three recorded signals: the digital touch flag, the continuous touch level, and the squeeze distance. FrameBridge uses the squeeze distance for L2/R2. The D-pad shares one touch surface across its four directional clicks.

Grab touch has a recorded location on both hands. No fixed input assignment for the grab press or its full-click stage has been found yet.... Digital button field bits 4 and 10–15 have no physical label in the measured mapping yet....
