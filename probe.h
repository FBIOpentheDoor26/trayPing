#ifndef TRAYPING_PROBE_H
#define TRAYPING_PROBE_H

#include <winsock2.h>
#include <windows.h>

#define TARGET_LENGTH 512
#define PROXY_LENGTH 256
#define TARGET_COUNT 3

enum { MODE_ICMP, MODE_HTTP };
enum { PROXY_SYSTEM, PROXY_MANUAL, PROXY_DIRECT };
enum { PROBE_PENDING = -1, PROBE_ERROR = -2, PROBE_TIMEOUT = -3 };

typedef struct {
    WCHAR target[TARGET_COUNT][TARGET_LENGTH];
    WCHAR proxy[TARGET_COUNT][PROXY_LENGTH];
    DWORD interval_ms;
    DWORD timeout_ms;
    DWORD stats_seconds;
    int font_size;
    int mode[TARGET_COUNT];
    int proxy_mode[TARGET_COUNT];
    BOOL alert_enabled;
    DWORD alert_seconds;
    COLORREF text_color[TARGET_COUNT];
    BOOL hide_units;
    BOOL visible[TARGET_COUNT];
    WCHAR font_face[LF_FACESIZE];
    LONG font_weight;
    BOOL font_italic;
} Settings;

BOOL valid_target(const WCHAR *target);
BOOL valid_proxy(const WCHAR *proxy);
int measure_ping(const Settings *settings, int row);

#endif
