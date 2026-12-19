#pragma once

#include <windows.h>
#include <stdint.h>
#include "core/Settings.h"

enum { SNAP_LIVE_API = 2, SNAP_SCROLL = 1, SNAP_RECORD = 2 };
enum { SNAP_RETURN = 0, SNAP_LONG_IMAGE = 1, SNAP_WEBP_SAVED = 2, SNAP_LONG_EDIT = 3, SNAP_EXIT = 4, SNAP_LIVE_ERROR = -1 };

typedef struct SnapLiveOptions {
    uint32_t size;        // sizeof(SnapLiveOptions)
    uint32_t version;     // SNAP_LIVE_API
    int mode;             // SNAP_SCROLL or SNAP_RECORD
    RECT selection;       // absolute physical pixels, [left, right) x [top, bottom)
    HANDLE activate;      // optional auto-reset event for second launch; may be NULL
    void* context;
    // Copy pixels before returning. Tightly packed, top down, opaque BGRA.
    BOOL (WINAPI *acceptImage)(void* context, const uint32_t* pixels, int width, int height);
    const snap::Settings* settings{};
    HANDLE stopRecording{}; // optional event for the recording hotkey
    bool (*saveRecording)(void* context, const unsigned char* bytes, size_t size, int width, int height){};
} SnapLiveOptions;

// Call on the UI thread after hiding the overlays.
extern "C" int WINAPI SnapLiveRun(const SnapLiveOptions* options);
