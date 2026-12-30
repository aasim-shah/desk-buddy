#pragma once
// Public keys (P-256, uncompressed, 65 bytes starting with 0x04) for signed updates sent by the voice server, see ota.h.
// This placeholder is not a valid key, so the board refuses every update of that kind.
// Updates over USB (make flash) and from the board's own web page (make ota) do not need it.
static const unsigned char OTA_KEYS[][65] = {
  {0},
};
