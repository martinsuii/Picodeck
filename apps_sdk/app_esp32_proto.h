// ****************************************************************************
//
//          PicoDeck custom app — esp32-ctrl protocol helpers (internal)
//
//   Pure C helpers kept separate from the UART transport so they can also be
//   compiled and tested on the host. See esp32-ctrl/docs.md for the wire
//   protocol: newline JSON requests, one JSON object per response line.
//
// ****************************************************************************

#ifndef _APP_ESP32_PROTO_H
#define _APP_ESP32_PROTO_H

#include <stdint.h>

// Build {"id":"<id>","cmd":"<escaped cmd>"}\n into out. Returns the wire
// length (without NUL) on success, or -1 when out is too small/invalid.
int AppEsp32ProtoBuildRequest(const char* cmd, uint32_t id, char* out, int max);

// True when line starts with {"event": (asynchronous esp32-ctrl event).
int AppEsp32ProtoIsEvent(const char* line);

// True when line is the response for request id ({"id":"<id>",...}).
int AppEsp32ProtoMatchesId(const char* line, uint32_t id);

// Find a top-level member in a JSON object and return a pointer to its value.
// Nested objects/arrays are skipped while scanning, so nested keys never match.
const char* AppEsp32ProtoFind(const char* json, const char* key);

// Skip one JSON value and return the pointer just past it.
const char* AppEsp32ProtoSkipValue(const char* p);

// Typed value parsers. Return 1 on success, 0/negative on invalid/overflow.
int AppEsp32ProtoParseInt(const char* value, int* out);
int AppEsp32ProtoParseBool(const char* value, int* out);
int AppEsp32ProtoParseString(const char* value, char* out, int max);
int AppEsp32ProtoParseHex(const char* value, uint8_t* out, int max);

// Parse a JSON array of decimal integers into out (up to max entries).
// Returns entry count, or negative when the array is malformed.
int AppEsp32ProtoParseIntArray(const char* value, int* out, int max);

#endif // _APP_ESP32_PROTO_H
