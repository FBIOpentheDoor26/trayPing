#ifndef UNICODE
#define UNICODE
#endif
#include "probe.h"
#include <commdlg.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <process.h>
#include <shellapi.h>
#include <stddef.h>
#include <strsafe.h>
#include <wchar.h>

#define APP_NAME L"TrayPing"
#define CONFIG_KEY L"Software\\TrayPing"
#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define CONFIG_VALUE L"Settings2"
#define TRAY_EVENT (WM_APP + 1)
#define STATUS_CLASS L"TrayPing.Status"
#define PANEL_EX_STYLE (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)
#define MIN_INTERVAL 250
#define MAX_INTERVAL 600000
#define MIN_TIMEOUT 50
#define MAX_TIMEOUT 60000
#define MAX_STATS_SECONDS 3600
#define MAX_ALERT_SECONDS 3600
#define MIN_FONT_POINTS 6
#define MAX_FONT_POINTS 24
#define HISTORY_SIZE (MAX_STATS_SECONDS * 1000 / MIN_INTERVAL + 2)

enum {
    ID_TARGET_1 = 100, ID_TARGET_2, ID_TARGET_3, ID_MODE, ID_MODE_2, ID_MODE_3,
    ID_VISIBLE_1, ID_VISIBLE_2, ID_VISIBLE_3,
    ID_PROXY_MODE_1, ID_PROXY_MODE_2, ID_PROXY_MODE_3,
    ID_PROXY_1, ID_PROXY_2, ID_PROXY_3, ID_FONT,
    ID_INTERVAL, ID_TIMEOUT, ID_STATS, ID_STARTUP,
    ID_ALERT_ENABLED, ID_ALERT_SECONDS, ID_COLOR_1, ID_COLOR_2, ID_COLOR_3, ID_SHOW_UNITS,
    ID_TRAY_SETTINGS, ID_TRAY_EXIT
};

typedef struct {
    WCHAR target[2][TARGET_LENGTH];
    WCHAR proxy[PROXY_LENGTH];
    DWORD interval_ms, timeout_ms, stats_seconds;
    int font_size, mode[2], proxy_mode;
    BOOL alert_enabled;
    DWORD alert_seconds;
    COLORREF text_color[2];
    BOOL hide_units;
} LegacySettings;

typedef struct {
    ULONGLONG when;
    int latency;
} Sample;

typedef struct {
    Settings settings;
    int row;
    int result;
    ULONGLONG finished;
} ProbeJob;

typedef struct {
    HANDLE thread;
    ProbeJob job;
    ULONGLONG deadline;
    ULONGLONG next_due;
    ULONGLONG failure_since;
    BOOL reported;
    BOOL flash_on;
    int current;
    Sample history[HISTORY_SIZE];
    unsigned next_sample;
    unsigned sample_count;
} Monitor;

static const WCHAR *const presets[] = {
    L"163.com", L"apple.com", L"baidu.com", L"bilibili.com", L"bing.com",
    L"cloudflare.com", L"facebook.com", L"google.com", L"jd.com", L"microsoft.com",
    L"qq.com", L"taobao.com", L"wikipedia.org", L"x.com", L"youtube.com"
};

static Settings settings = {
    .target = {L"baidu.com", L"google.com", L"cloudflare.com"},
    .interval_ms = 2000, .timeout_ms = 1500, .stats_seconds = 60,
    .font_size = 105,
    .alert_enabled = FALSE, .alert_seconds = 10,
    .text_color = {RGB(159, 237, 181), RGB(155, 218, 255), RGB(255, 221, 142)},
    .visible = {TRUE, TRUE, FALSE},
    .font_face = L"Segoe UI",
    .font_weight = FW_NORMAL
};
static Monitor monitors[TARGET_COUNT];
static HINSTANCE instance;
static HWND main_window, settings_window, stats_labels[TARGET_COUNT];
static HWND status_window, hint_window;
static HWND status_parent, failed_taskbar;
static HFONT ui_font;
static NOTIFYICONDATAW tray;
static UINT taskbar_created;
static BOOL tray_added, tray_v4;
static BOOL tracking_status;
static BOOL hint_active;
static TOOLINFOW hint_tool;
static COLORREF dialog_colors[TARGET_COUNT];
static COLORREF custom_colors[16];
static LOGFONTW dialog_font;
static int dialog_font_size;
static WCHAR hint_text[280];
static UINT ui_dpi = 96;

typedef struct {
    int count;
    int width;
    int target[TARGET_COUNT];
    RECT cell[TARGET_COUNT];
} PanelLayout;
static PanelLayout panel_layout;

static void update_status_layout(void);
static BOOL render_status(void);

static BOOL settings_valid(const Settings *value)
{
    for (int i = 0; i < TARGET_COUNT; ++i)
        if ((value->mode[i] != MODE_ICMP && value->mode[i] != MODE_HTTP) ||
            value->proxy_mode[i] < PROXY_SYSTEM || value->proxy_mode[i] > PROXY_DIRECT ||
            !valid_target(value->target[i]) ||
            (value->mode[i] == MODE_HTTP && value->proxy_mode[i] == PROXY_MANUAL &&
             !valid_proxy(value->proxy[i]))) return FALSE;
    return value->interval_ms >= MIN_INTERVAL && value->interval_ms <= MAX_INTERVAL &&
        value->timeout_ms >= MIN_TIMEOUT && value->timeout_ms <= MAX_TIMEOUT &&
        value->stats_seconds >= 1 && value->stats_seconds <= MAX_STATS_SECONDS &&
        value->alert_seconds >= 1 && value->alert_seconds <= MAX_ALERT_SECONDS &&
        value->font_size >= MIN_FONT_POINTS * 10 && value->font_size <= MAX_FONT_POINTS * 10 &&
        value->font_face[0] && value->font_weight >= 1 && value->font_weight <= 1000;
}

static int migrate_font_size(int size)
{
    if (size < 6 || size > 8) return settings.font_size;
    return MulDiv(size * 2 - 2, 720, 96);
}

static BOOL read_legacy_settings(Settings *value)
{
    LegacySettings legacy = {.alert_seconds = value->alert_seconds};
    legacy.text_color[0] = value->text_color[0];
    legacy.text_color[1] = value->text_color[1];
    DWORD size = sizeof(legacy);
    if (RegGetValueW(HKEY_CURRENT_USER, CONFIG_KEY, L"Settings1", RRF_RT_REG_BINARY,
                     NULL, &legacy, &size) != ERROR_SUCCESS) return FALSE;
    if (size == offsetof(LegacySettings, proxy_mode)) {
        legacy.proxy_mode = legacy.mode[1];
        legacy.mode[1] = legacy.mode[0];
    } else if (size != offsetof(LegacySettings, alert_enabled) &&
               size != offsetof(LegacySettings, text_color) && size != sizeof(legacy)) {
        return FALSE;
    }
    CopyMemory(value->target, legacy.target, sizeof(legacy.target));
    for (int i = 0; i < 2; ++i) {
        CopyMemory(value->proxy[i], legacy.proxy, sizeof(legacy.proxy));
        value->proxy_mode[i] = legacy.proxy_mode;
    }
    CopyMemory(value->mode, legacy.mode, sizeof(legacy.mode));
    CopyMemory(value->text_color, legacy.text_color, sizeof(legacy.text_color));
    value->interval_ms = legacy.interval_ms;
    value->timeout_ms = legacy.timeout_ms;
    value->stats_seconds = legacy.stats_seconds;
    value->font_size = migrate_font_size(legacy.font_size);
    value->alert_enabled = legacy.alert_enabled;
    value->alert_seconds = legacy.alert_seconds;
    value->hide_units = legacy.hide_units;
    return TRUE;
}

static void read_settings(void)
{
    Settings value = settings;
    DWORD size = sizeof(value);
    LSTATUS error = RegGetValueW(HKEY_CURRENT_USER, CONFIG_KEY, CONFIG_VALUE, RRF_RT_REG_BINARY,
                                 NULL, &value, &size);
    if (error == ERROR_FILE_NOT_FOUND) {
        if (!read_legacy_settings(&value)) return;
    } else if (error != ERROR_SUCCESS) {
        return;
    } else if (size == offsetof(Settings, font_face)) {
        value.font_size = migrate_font_size(value.font_size);
    } else if (size != sizeof(value)) {
        return;
    }
    value.font_face[LF_FACESIZE - 1] = L'\0';
    for (int i = 0; i < TARGET_COUNT; ++i) {
        value.target[i][TARGET_LENGTH - 1] = L'\0';
        value.proxy[i][PROXY_LENGTH - 1] = L'\0';
    }
    if (settings_valid(&value)) settings = value;
}

static LSTATUS write_settings(const Settings *value)
{
    return RegSetKeyValueW(HKEY_CURRENT_USER, CONFIG_KEY, CONFIG_VALUE, REG_BINARY,
                           value, sizeof(*value));
}

static BOOL startup_enabled(void)
{
    DWORD size = 0;
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, APP_NAME, RRF_RT_REG_SZ,
                        NULL, NULL, &size) == ERROR_SUCCESS;
}

static LSTATUS set_startup(BOOL enabled)
{
    if (!enabled) {
        LSTATUS status = RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN_KEY, APP_NAME);
        return status == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : status;
    }
    WCHAR path[MAX_PATH], command[MAX_PATH + 3];
    DWORD length = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return ERROR_FILENAME_EXCED_RANGE;
    StringCchPrintfW(command, ARRAYSIZE(command), L"\"%ls\"", path);
    /* Windows limits entries in Run to 260 characters. */
    if (wcslen(command) >= 260) return ERROR_FILENAME_EXCED_RANGE;
    return RegSetKeyValueW(HKEY_CURRENT_USER, RUN_KEY, APP_NAME, REG_SZ, command,
                           (DWORD)((wcslen(command) + 1) * sizeof(WCHAR)));
}

static void format_current(int value, WCHAR *out, size_t length)
{
    if (value >= 0) StringCchPrintfW(out, length, L"%d ms", value);
    else if (value == PROBE_PENDING) StringCchCopyW(out, length, L"等待探测");
    else if (value == PROBE_TIMEOUT) StringCchCopyW(out, length, L"超时");
    else StringCchCopyW(out, length, L"失败");
}

static void format_stats(const Monitor *monitor, ULONGLONG now, BOOL compact,
                         WCHAR *out, size_t length)
{
    unsigned total = 0, success = 0;
    ULONGLONG sum = 0;
    unsigned index = monitor->next_sample;
    for (unsigned i = 0; i < monitor->sample_count; ++i) {
        index = (index + HISTORY_SIZE - 1) % HISTORY_SIZE;
        const Sample *sample = &monitor->history[index];
        if (now - sample->when >= settings.stats_seconds * 1000ULL) break;
        ++total;
        if (sample->latency >= 0) {
            ++success;
            sum += (unsigned)sample->latency;
        }
    }
    WCHAR avg[16] = L"—", loss[16] = L"—";
    if (success) {
        unsigned tenths = (unsigned)((sum * 10 + success / 2) / success);
        StringCchPrintfW(avg, ARRAYSIZE(avg), L"%u.%u ms", tenths / 10, tenths % 10);
    }
    if (total) {
        unsigned tenths = ((total - success) * 1000 + total / 2) / total;
        StringCchPrintfW(loss, ARRAYSIZE(loss), L"%u.%u%%", tenths / 10, tenths % 10);
    }
    if (compact) StringCchPrintfW(out, length, L"均值 %ls · 丢包 %ls", avg, loss);
    else StringCchPrintfW(out, length, L"均值 %ls    丢包率 %ls    样本 %u", avg, loss, total);
}

static void refresh_text(void)
{
    WCHAR current[16], stats[48], label[96], tip[ARRAYSIZE(hint_text)];
    ULONGLONG now = GetTickCount64();
    StringCchPrintfW(tip, ARRAYSIZE(tip), L"近 %lu 秒", (unsigned long)settings.stats_seconds);
    for (int i = 0; i < TARGET_COUNT; ++i) {
        format_current(monitors[i].current, current, ARRAYSIZE(current));
        if (settings.visible[i]) {
            format_stats(&monitors[i], now, TRUE, stats, ARRAYSIZE(stats));
            StringCchPrintfW(label, ARRAYSIZE(label), L"\n%d. %.22ls  %ls · %ls",
                             i + 1, settings.target[i], current, stats);
            StringCchCatW(tip, ARRAYSIZE(tip), label);
        }
        if (settings_window) {
            WCHAR detail[64];
            format_stats(&monitors[i], now, FALSE, detail, ARRAYSIZE(detail));
            StringCchPrintfW(label, ARRAYSIZE(label), L"目标 %d    %ls    %ls", i + 1, current, detail);
            WCHAR old_label[ARRAYSIZE(label)];
            GetWindowTextW(stats_labels[i], old_label, ARRAYSIZE(old_label));
            if (wcscmp(old_label, label) != 0) SetWindowTextW(stats_labels[i], label);
        }
    }
    if (wcscmp(tip, hint_text) != 0) {
        StringCchCopyW(hint_text, ARRAYSIZE(hint_text), tip);
        if (hint_window) SendMessageW(hint_window, TTM_UPDATETIPTEXTW, 0, (LPARAM)&hint_tool);
    }
}

static void add_tray_icon(void)
{
    if (tray_added) return;
    tray.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    tray_added = Shell_NotifyIconW(NIM_ADD, &tray);
    if (tray_added) {
        tray.uVersion = NOTIFYICON_VERSION_4;
        tray_v4 = Shell_NotifyIconW(NIM_SETVERSION, &tray);
    }
}

static unsigned __stdcall probe_thread(void *parameter)
{
    ProbeJob *job = parameter;
    job->result = measure_ping(&job->settings, job->row);
    job->finished = GetTickCount64();
    return 0;
}

static void record_result(Monitor *monitor, int value, ULONGLONG when)
{
    if (value >= 0) monitor->failure_since = 0;
    else if (!monitor->failure_since) monitor->failure_since = when;
    monitor->current = value;
    monitor->reported = TRUE;
    monitor->history[monitor->next_sample] = (Sample){when, value};
    monitor->next_sample = (monitor->next_sample + 1) % HISTORY_SIZE;
    if (monitor->sample_count < HISTORY_SIZE) ++monitor->sample_count;
}

static BOOL alert_flash_on(const Monitor *monitor, ULONGLONG now)
{
    if (!settings.alert_enabled || !monitor->failure_since || now < monitor->failure_since) return FALSE;
    ULONGLONG elapsed = now - monitor->failure_since;
    ULONGLONG threshold = settings.alert_seconds * 1000ULL;
    return elapsed >= threshold && ((elapsed - threshold) / 500) % 2 == 0;
}

static void poll_monitors(void)
{
    ULONGLONG now = GetTickCount64();
    BOOL redraw = FALSE;
    for (int i = 0; i < TARGET_COUNT; ++i) {
        Monitor *monitor = &monitors[i];
        if (monitor->thread && WaitForSingleObject(monitor->thread, 0) == WAIT_OBJECT_0) {
            CloseHandle(monitor->thread);
            monitor->thread = NULL;
            if (!monitor->reported) {
                BOOL timed_out = monitor->job.finished >= monitor->deadline;
                record_result(monitor, timed_out ? PROBE_TIMEOUT : monitor->job.result,
                              timed_out ? monitor->deadline : monitor->job.finished);
                redraw = TRUE;
            }
        }
        if (monitor->thread && !monitor->reported && now >= monitor->deadline) {
            record_result(monitor, PROBE_TIMEOUT, monitor->deadline);
            redraw = TRUE;
        }
        if (!monitor->thread && now >= monitor->next_due) {
            monitor->job.settings = settings;
            monitor->job.row = i;
            monitor->deadline = now + settings.timeout_ms;
            monitor->next_due = now + settings.interval_ms;
            monitor->reported = FALSE;
            monitor->thread = (HANDLE)_beginthreadex(NULL, 0, probe_thread, &monitor->job, 0, NULL);
            if (!monitor->thread) {
                record_result(monitor, PROBE_ERROR, now);
                redraw = TRUE;
            }
        }
        BOOL flash_on = alert_flash_on(monitor, now);
        if (flash_on != monitor->flash_on) {
            monitor->flash_on = flash_on;
            redraw = TRUE;
        }
    }
    static ULONGLONG next_text_refresh;
    if (redraw || now >= next_text_refresh) {
        next_text_refresh = now + 500;
        add_tray_icon();
        update_status_layout();
        if (redraw) render_status();
        refresh_text();
    }
}

static int scale(int pixels)
{
    return MulDiv(pixels, ui_dpi, 96);
}

static void format_panel_value(int target, WCHAR *text, size_t length)
{
    int value = monitors[target].current;
    if (settings.hide_units && value >= 0)
        StringCchPrintfW(text, length, L"%d", value);
    else
        format_current(value, text, length);
}

static HFONT create_panel_font(HDC dc, int cell_height)
{
    LOGFONTW font = {0};
    font.lfHeight = -MulDiv(settings.font_size, ui_dpi, 720);
    font.lfWeight = settings.font_weight;
    font.lfItalic = settings.font_italic != FALSE;
    font.lfCharSet = DEFAULT_CHARSET;
    font.lfQuality = ANTIALIASED_QUALITY;
    StringCchCopyW(font.lfFaceName, ARRAYSIZE(font.lfFaceName), settings.font_face);
    HFONT handle = CreateFontIndirectW(&font);
    if (!handle || !dc) return handle;
    HGDIOBJ previous = SelectObject(dc, handle);
    TEXTMETRICW metrics;
    BOOL fits = GetTextMetricsW(dc, &metrics) && metrics.tmHeight <= cell_height;
    SelectObject(dc, previous);
    if (fits) return handle;
    DeleteObject(handle);
    font.lfHeight = cell_height;
    return CreateFontIndirectW(&font);
}

static PanelLayout measure_panel(int height)
{
    PanelLayout layout = {0};
    for (int i = 0; i < TARGET_COUNT; ++i)
        if (settings.visible[i]) layout.target[layout.count++] = i;
    if (!layout.count) return layout;
    HDC dc = CreateCompatibleDC(NULL);
    HFONT font = create_panel_font(dc, height / layout.count);
    HGDIOBJ old_font = dc ? SelectObject(dc, font ? font : ui_font) : NULL;
    for (int i = 0; i < layout.count; ++i) {
        WCHAR text[16];
        format_panel_value(layout.target[i], text, ARRAYSIZE(text));
        SIZE size;
        int width = dc && GetTextExtentPoint32W(dc, text, lstrlenW(text), &size)
            ? size.cx + scale(8) : scale(60);
        if (width > layout.width) layout.width = width;
    }
    for (int i = 0; i < layout.count; ++i)
        layout.cell[i] = (RECT){0, i * height / layout.count,
                                layout.width, (i + 1) * height / layout.count};
    if (old_font) SelectObject(dc, old_font);
    if (font) DeleteObject(font);
    if (dc) DeleteDC(dc);
    return layout;
}

static void hide_hint(void)
{
    if (!hint_active) return;
    SendMessageW(hint_window, TTM_TRACKACTIVATE, FALSE, (LPARAM)&hint_tool);
    hint_active = FALSE;
}

static void position_hint(void)
{
    RECT panel;
    if (!hint_window || !GetWindowRect(status_window, &panel)) return;
    POINT cursor;
    if (!GetCursorPos(&cursor) || !PtInRect(&panel, cursor))
        cursor = (POINT){(panel.left + panel.right) / 2, (panel.top + panel.bottom) / 2};
    MONITORINFO monitor = {.cbSize = sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    LRESULT size = SendMessageW(hint_window, TTM_GETBUBBLESIZE, 0, (LPARAM)&hint_tool);
    int width = size ? LOWORD(size) : scale(330);
    int height = size ? HIWORD(size) : scale(90);
    int x = cursor.x - width / 2;
    if (x + width > monitor.rcWork.right) x = monitor.rcWork.right - width;
    if (x < monitor.rcWork.left) x = monitor.rcWork.left;
    int y = cursor.y - height - scale(12);
    if (y < monitor.rcWork.top) y = monitor.rcWork.top;
    SendMessageW(hint_window, TTM_TRACKPOSITION, 0, MAKELPARAM(x, y));
}

static void show_hint(void)
{
    if (!hint_window || hint_active) return;
    position_hint();
    SendMessageW(hint_window, TTM_TRACKACTIVATE, TRUE, (LPARAM)&hint_tool);
    hint_active = TRUE;
    /* The native control reports its exact bubble dimensions after activation. */
    position_hint();
}

static void create_hint(void)
{
    INITCOMMONCONTROLSEX controls = {.dwSize = sizeof(controls), .dwICC = ICC_WIN95_CLASSES};
    if (!InitCommonControlsEx(&controls)) return;
    hint_window = CreateWindowExW(PANEL_EX_STYLE | WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, CW_USEDEFAULT, CW_USEDEFAULT,
        CW_USEDEFAULT, CW_USEDEFAULT, main_window, NULL, instance, NULL);
    if (!hint_window) return;
    hint_tool.cbSize = sizeof(hint_tool);
    hint_tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    hint_tool.hwnd = main_window;
    hint_tool.uId = 1;
    hint_tool.lpszText = hint_text;
    if (!SendMessageW(hint_window, TTM_ADDTOOLW, 0, (LPARAM)&hint_tool)) {
        DestroyWindow(hint_window);
        hint_window = NULL;
        return;
    }
    SendMessageW(hint_window, TTM_SETMAXTIPWIDTH, 0, scale(470));
}

static void create_status_window(HWND taskbar)
{
    if (status_window) DestroyWindow(status_window);
    status_parent = NULL;
    DPI_AWARENESS_CONTEXT previous_dpi = NULL;
    if (taskbar) {
        DPI_AWARENESS_CONTEXT taskbar_dpi = GetWindowDpiAwarenessContext(taskbar);
        if (taskbar_dpi) previous_dpi = SetThreadDpiAwarenessContext(taskbar_dpi);
    }
    status_window = CreateWindowExW(PANEL_EX_STYLE | WS_EX_LAYERED | WS_EX_TOPMOST, STATUS_CLASS,
        L"TrayPing 延迟", WS_POPUP, 0, 0, 0, 0, main_window, NULL, instance, NULL);
    if (taskbar && status_window) {
        SetWindowLongPtrW(status_window, GWL_STYLE, WS_CHILD | WS_CLIPSIBLINGS);
        SetWindowLongPtrW(status_window, GWL_EXSTYLE, PANEL_EX_STYLE | WS_EX_LAYERED);
        SetParent(status_window, taskbar);
        if (GetAncestor(status_window, GA_PARENT) == taskbar) {
            status_parent = taskbar;
        } else {
            DestroyWindow(status_window);
            failed_taskbar = taskbar;
        }
    }
    if (previous_dpi) SetThreadDpiAwarenessContext(previous_dpi);
    if (taskbar && !status_window) {
        failed_taskbar = taskbar;
        create_status_window(NULL);
    }
}

static void update_status_layout(void)
{
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    HWND notification = taskbar ? FindWindowExW(taskbar, NULL, L"TrayNotifyWnd", NULL) : NULL;
    RECT bar, area;
    MONITORINFO monitor = {.cbSize = sizeof(monitor)};
    if (!taskbar || !notification || !IsWindowVisible(taskbar) ||
        !GetWindowRect(taskbar, &bar) || !GetWindowRect(notification, &area) ||
        !GetMonitorInfoW(MonitorFromWindow(taskbar, MONITOR_DEFAULTTONEAREST), &monitor)) goto hidden;
    if (bar.right - bar.left <= bar.bottom - bar.top ||
        bar.top < monitor.rcMonitor.top || bar.bottom > monitor.rcMonitor.bottom) goto hidden;

    HWND foreground = GetForegroundWindow();
    RECT foreground_rect;
    if (foreground && foreground != taskbar && foreground != GetShellWindow() &&
        SUCCEEDED(DwmGetWindowAttribute(foreground, DWMWA_EXTENDED_FRAME_BOUNDS,
                                        &foreground_rect, sizeof(foreground_rect))) &&
        foreground_rect.left <= monitor.rcMonitor.left && foreground_rect.right >= monitor.rcMonitor.right &&
        foreground_rect.top <= monitor.rcMonitor.top && foreground_rect.bottom >= monitor.rcMonitor.bottom)
        goto hidden;

    int height = bar.bottom - bar.top - scale(4);
    if (height > scale(44)) height = scale(44);
    if (height < scale(26)) goto hidden;
    panel_layout = measure_panel(height);
    if (!panel_layout.count) goto hidden;
    int width = panel_layout.width;
    int x = area.left - scale(4) - width;
    int y = bar.top + (bar.bottom - bar.top - height) / 2;
    HWND buttons = FindWindowExW(taskbar, NULL, L"ReBarWindow32", NULL);
    RECT button_area;
    BOOL room_on_bar = x >= bar.left && !(buttons && IsWindowVisible(buttons) &&
        GetWindowRect(buttons, &button_area) && button_area.right > x);
    if (!room_on_bar) {
        x = area.left - scale(4) - width;
        if (x < bar.left) x = bar.right - width - scale(4);
        y = bar.top - height - scale(4);
        if (y < monitor.rcMonitor.top) y = bar.bottom + scale(4);
    }
    HWND parent = room_on_bar && taskbar != failed_taskbar ? taskbar : NULL;
    if (!status_window || parent != status_parent) create_status_window(parent);
    if (!status_window) return;

    POINT position = {x, y};
    if (status_parent) ScreenToClient(status_parent, &position);
    HWND z_order = status_parent ? HWND_TOP : HWND_TOPMOST;
    RECT previous;
    GetWindowRect(status_window, &previous);
    if (!IsWindowVisible(status_window) || previous.left != x || previous.top != y ||
        previous.right != x + width || previous.bottom != y + height) {
        SetWindowPos(status_window, z_order, position.x, position.y, width, height,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
        if (!render_status() && status_parent) {
            failed_taskbar = taskbar;
            create_status_window(NULL);
            if (status_window) {
                SetWindowPos(status_window, HWND_TOPMOST, x, y, width, height,
                             SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
                render_status();
            }
        }
    } else {
        POINT center = {x + width / 2, y + height / 2};
        HWND hit = WindowFromPoint(center);
        if (hit != status_window && GetAncestor(hit, GA_ROOT) == taskbar)
            SetWindowPos(status_window, z_order, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    return;

hidden:
    hide_hint();
    if (IsWindowVisible(status_window)) ShowWindow(status_window, SW_HIDE);
}

static BOOL render_status(void)
{
    if (!IsWindowVisible(status_window)) return FALSE;
    RECT bounds;
    if (!GetClientRect(status_window, &bounds) || bounds.right < 1 || bounds.bottom < 2) return FALSE;
    int width = bounds.right, height = bounds.bottom;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    DWORD *pixels;
    HBITMAP bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);
    HDC dc = CreateCompatibleDC(NULL);
    BOOL rendered = FALSE;
    if (bitmap && dc) {
        ZeroMemory(pixels, (size_t)width * height * sizeof(*pixels));
        HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        HFONT font = create_panel_font(dc, panel_layout.cell[0].bottom);
        HGDIOBJ old_font = SelectObject(dc, font ? font : ui_font);
        for (int i = 0; i < panel_layout.count; ++i) {
            WCHAR text[16];
            format_panel_value(panel_layout.target[i], text, ARRAYSIZE(text));
            DrawTextW(dc, text, -1, &panel_layout.cell[i],
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        GdiFlush();
        for (int i = 0; i < panel_layout.count; ++i) {
            int row = panel_layout.target[i];
            RECT cell = panel_layout.cell[i];
            COLORREF color = monitors[row].flash_on ? RGB(255, 72, 80) : settings.text_color[row];
            for (int y = cell.top; y < cell.bottom && y < height; ++y)
            for (int x = cell.left; x < cell.right && x < width; ++x) {
                DWORD *pixel = &pixels[y * width + x];
                DWORD alpha = *pixel & 0xff;
                /* Keep the gaps between glyphs responsive to hover and clicks. */
                *pixel = alpha ? (alpha << 24) |
                    ((GetRValue(color) * alpha / 255) << 16) |
                    ((GetGValue(color) * alpha / 255) << 8) |
                    (GetBValue(color) * alpha / 255) : 0x01000000;
            }
        }
        POINT source = {0, 0};
        SIZE size = {width, height};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        rendered = UpdateLayeredWindow(status_window, NULL, NULL, &size, dc, &source, 0, &blend, ULW_ALPHA);
        SelectObject(dc, old_font);
        if (font) DeleteObject(font);
        SelectObject(dc, old_bitmap);
    }
    if (dc) DeleteDC(dc);
    if (bitmap) DeleteObject(bitmap);
    return rendered;
}

static HWND control(HWND parent, const WCHAR *type, const WCHAR *text,
                    DWORD style, int id, int x, int y, int width, int height)
{
    HWND window = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
        scale(x), scale(y), scale(width), scale(height),
        parent, (HMENU)(INT_PTR)id, instance, NULL);
    if (window) SendMessageW(window, WM_SETFONT, (WPARAM)ui_font, FALSE);
    return window;
}

static void label(HWND parent, const WCHAR *text, int x, int y, int width)
{
    control(parent, L"STATIC", text, 0, 0, x, y, width, 20);
}

static void number_field(HWND parent, int id, DWORD value, int x, int y, int width)
{
    WCHAR text[12];
    StringCchPrintfW(text, ARRAYSIZE(text), L"%lu", (unsigned long)value);
    HWND entry = control(parent, L"EDIT", text, WS_TABSTOP | WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL,
                         id, x, y, width, 24);
    SendMessageW(entry, EM_SETLIMITTEXT, 6, 0);
}

static int selection(HWND window, int id)
{
    return (int)SendDlgItemMessageW(window, id, CB_GETCURSEL, 0, 0);
}

static void update_proxy_fields(HWND window, int row)
{
    int mode = ID_PROXY_MODE_1 + row;
    BOOL http = selection(window, ID_MODE + row) == MODE_HTTP;
    EnableWindow(GetDlgItem(window, mode), http);
    EnableWindow(GetDlgItem(window, ID_PROXY_1 + row), http && selection(window, mode) == PROXY_MANUAL);
}

static void update_color_button(HWND window, int row)
{
    COLORREF color = dialog_colors[row];
    WCHAR text[24];
    StringCchPrintfW(text, ARRAYSIZE(text), L"%d  #%02X%02X%02X", row + 1,
                     (unsigned)GetRValue(color), (unsigned)GetGValue(color), (unsigned)GetBValue(color));
    SetDlgItemTextW(window, ID_COLOR_1 + row, text);
}

static void select_color(HWND window, int row)
{
    CHOOSECOLORW picker = {0};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = window;
    picker.rgbResult = dialog_colors[row];
    picker.lpCustColors = custom_colors;
    picker.Flags = CC_RGBINIT | CC_FULLOPEN;
    if (ChooseColorW(&picker)) {
        dialog_colors[row] = picker.rgbResult;
        update_color_button(window, row);
    }
}

static void update_font_button(HWND window)
{
    WCHAR text[96], size[16];
    if (dialog_font_size % 10)
        StringCchPrintfW(size, ARRAYSIZE(size), L"%d.%d", dialog_font_size / 10, dialog_font_size % 10);
    else
        StringCchPrintfW(size, ARRAYSIZE(size), L"%d", dialog_font_size / 10);
    LONG weight = dialog_font.lfWeight;
    const WCHAR *style = weight < FW_NORMAL ? L"细体" : weight < FW_MEDIUM ? L"常规" :
                         weight < FW_SEMIBOLD ? L"中等" : weight < FW_BOLD ? L"半粗" : L"粗体";
    StringCchPrintfW(text, ARRAYSIZE(text), L"%.19ls · %ls pt · %ls%ls…",
                     dialog_font.lfFaceName, size, style, dialog_font.lfItalic ? L"斜体" : L"");
    SetDlgItemTextW(window, ID_FONT, text);
}

static void select_panel_font(HWND window)
{
    LOGFONTW choice = dialog_font;
    CHOOSEFONTW picker = {0};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = window;
    picker.lpLogFont = &choice;
    picker.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_LIMITSIZE | CF_FORCEFONTEXIST;
    picker.nSizeMin = MIN_FONT_POINTS;
    picker.nSizeMax = MAX_FONT_POINTS;
    if (!ChooseFontW(&picker)) return;
    dialog_font = choice;
    if (!dialog_font.lfWeight) dialog_font.lfWeight = FW_NORMAL;
    dialog_font_size = picker.iPointSize;
    update_font_button(window);
}

static void create_settings_controls(HWND window)
{
    for (int i = 0; i < TARGET_COUNT; ++i) {
        int y = 16 + i * 66;
        WCHAR name[16];
        StringCchPrintfW(name, ARRAYSIZE(name), L"显示目标 %d", i + 1);
        HWND visible = control(window, L"BUTTON", name, WS_TABSTOP | BS_AUTOCHECKBOX,
                               ID_VISIBLE_1 + i, 18, y, 100, 24);
        SendMessageW(visible, BM_SETCHECK, settings.visible[i] ? BST_CHECKED : BST_UNCHECKED, 0);
        HWND target = control(window, WC_COMBOBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN | CBS_AUTOHSCROLL,
            ID_TARGET_1 + i, 128, y, 218, 190);
        SendMessageW(target, CB_LIMITTEXT, TARGET_LENGTH - 1, 0);
        for (size_t j = 0; j < ARRAYSIZE(presets); ++j)
            SendMessageW(target, CB_ADDSTRING, 0, (LPARAM)presets[j]);
        SetWindowTextW(target, settings.target[i]);
        HWND mode = control(window, WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST,
                           ID_MODE + i, 360, y, 122, 100);
        SendMessageW(mode, CB_ADDSTRING, 0, (LPARAM)L"ICMP Ping");
        SendMessageW(mode, CB_ADDSTRING, 0, (LPARAM)L"HTTPing");
        SendMessageW(mode, CB_SETCURSEL, settings.mode[i], 0);
        label(window, L"代理", 56, y + 32, 60);
        HWND proxy_mode = control(window, WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST,
                                  ID_PROXY_MODE_1 + i, 128, y + 28, 134, 110);
        SendMessageW(proxy_mode, CB_ADDSTRING, 0, (LPARAM)L"使用系统代理");
        SendMessageW(proxy_mode, CB_ADDSTRING, 0, (LPARAM)L"手动 HTTP 代理");
        SendMessageW(proxy_mode, CB_ADDSTRING, 0, (LPARAM)L"不使用代理");
        SendMessageW(proxy_mode, CB_SETCURSEL, settings.proxy_mode[i], 0);
        HWND proxy = control(window, L"EDIT", settings.proxy[i], WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
                             ID_PROXY_1 + i, 275, y + 28, 207, 24);
        SendMessageW(proxy, EM_SETLIMITTEXT, PROXY_LENGTH - 1, 0);
        SendMessageW(proxy, EM_SETCUEBANNER, FALSE, (LPARAM)L"例如 proxy.example.com:8080");
        update_proxy_fields(window, i);
    }
    label(window, L"任务栏字体", 18, 220, 100);
    ZeroMemory(&dialog_font, sizeof(dialog_font));
    StringCchCopyW(dialog_font.lfFaceName, ARRAYSIZE(dialog_font.lfFaceName), settings.font_face);
    dialog_font.lfCharSet = DEFAULT_CHARSET;
    dialog_font.lfWeight = settings.font_weight;
    dialog_font.lfItalic = settings.font_italic != FALSE;
    dialog_font.lfHeight = -MulDiv(settings.font_size, ui_dpi, 720);
    dialog_font_size = settings.font_size;
    control(window, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_FONT, 128, 216, 220, 24);
    update_font_button(window);

    HWND units = control(window, L"BUTTON", L"任务栏显示 ms", WS_TABSTOP | BS_AUTOCHECKBOX,
                         ID_SHOW_UNITS, 360, 216, 122, 24);
    SendMessageW(units, BM_SETCHECK, settings.hide_units ? BST_UNCHECKED : BST_CHECKED, 0);
    label(window, L"探测间隔 (ms)", 18, 258, 107);
    number_field(window, ID_INTERVAL, settings.interval_ms, 128, 254, 134);
    label(window, L"超时 (ms)", 283, 258, 72);
    number_field(window, ID_TIMEOUT, settings.timeout_ms, 360, 254, 122);
    label(window, L"统计窗口 (秒)", 18, 296, 107);
    number_field(window, ID_STATS, settings.stats_seconds, 128, 292, 134);
    HWND startup = control(window, L"BUTTON", L"登录 Windows 时启动", WS_TABSTOP | BS_AUTOCHECKBOX,
                           ID_STARTUP, 283, 292, 199, 24);
    SendMessageW(startup, BM_SETCHECK, startup_enabled() ? BST_CHECKED : BST_UNCHECKED, 0);
    HWND alert = control(window, L"BUTTON", L"持续失败时闪烁", WS_TABSTOP | BS_AUTOCHECKBOX,
                         ID_ALERT_ENABLED, 18, 330, 244, 24);
    SendMessageW(alert, BM_SETCHECK, settings.alert_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    label(window, L"持续 (秒)", 283, 334, 72);
    number_field(window, ID_ALERT_SECONDS, settings.alert_seconds, 360, 330, 122);
    EnableWindow(GetDlgItem(window, ID_ALERT_SECONDS), settings.alert_enabled);
    label(window, L"文字颜色", 18, 372, 100);
    for (int i = 0; i < TARGET_COUNT; ++i) {
        dialog_colors[i] = settings.text_color[i];
        control(window, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_COLOR_1 + i,
                128 + i * 115, 368, 106, 26);
        update_color_button(window, i);
    }
    control(window, L"BUTTON", L"当前结果及滑动窗口统计", BS_GROUPBOX, 0, 18, 408, 464, 108);
    for (int i = 0; i < TARGET_COUNT; ++i)
        stats_labels[i] = control(window, L"STATIC", L"", 0, 0, 32, 433 + i * 24, 428, 20);
    control(window, L"BUTTON", L"确定", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 290, 530, 90, 30);
    control(window, L"BUTTON", L"取消", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, 392, 530, 90, 30);
}

static BOOL read_number(HWND window, int id, DWORD minimum, DWORD maximum, DWORD *value)
{
    WCHAR text[12], *end;
    GetDlgItemTextW(window, id, text, ARRAYSIZE(text));
    unsigned long number = wcstoul(text, &end, 10);
    if (end == text || *end || number < minimum || number > maximum) {
        WCHAR message[100];
        StringCchPrintfW(message, ARRAYSIZE(message), L"请输入 %lu 到 %lu 之间的整数。",
                         (unsigned long)minimum, (unsigned long)maximum);
        MessageBoxW(window, message, APP_NAME, MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(window, id));
        return FALSE;
    }
    *value = (DWORD)number;
    return TRUE;
}

static void apply_settings(const Settings *value)
{
    for (int i = 0; i < TARGET_COUNT; ++i) {
        Monitor *monitor = &monitors[i];
        BOOL proxy_changed = value->mode[i] == MODE_HTTP &&
            (value->proxy_mode[i] != settings.proxy_mode[i] ||
             (value->proxy_mode[i] == PROXY_MANUAL && wcscmp(value->proxy[i], settings.proxy[i]) != 0));
        if (wcscmp(value->target[i], settings.target[i]) != 0 ||
            value->mode[i] != settings.mode[i] || value->timeout_ms != settings.timeout_ms || proxy_changed) {
            monitor->reported = TRUE;
            monitor->current = PROBE_PENDING;
            monitor->sample_count = 0;
            monitor->next_due = 0;
            monitor->failure_since = 0;
            monitor->flash_on = FALSE;
        }
        if (value->interval_ms != settings.interval_ms) monitor->next_due = 0;
    }
    settings = *value;
    update_status_layout();
    render_status();
    refresh_text();
    poll_monitors();
}

static void save_dialog(HWND window)
{
    Settings value = {0};
    for (int i = 0; i < TARGET_COUNT; ++i) {
        GetDlgItemTextW(window, ID_TARGET_1 + i, value.target[i], TARGET_LENGTH);
        if (!valid_target(value.target[i])) {
            MessageBoxW(window, L"请输入有效域名、IP 地址或 HTTP(S) URL。IPv6 地址请加方括号。",
                        APP_NAME, MB_OK | MB_ICONWARNING);
            SetFocus(GetDlgItem(window, ID_TARGET_1 + i));
            return;
        }
        value.mode[i] = selection(window, ID_MODE + i);
        value.text_color[i] = dialog_colors[i];
        value.visible[i] = IsDlgButtonChecked(window, ID_VISIBLE_1 + i) == BST_CHECKED;
        value.proxy_mode[i] = selection(window, ID_PROXY_MODE_1 + i);
        GetDlgItemTextW(window, ID_PROXY_1 + i, value.proxy[i], PROXY_LENGTH);
        if (value.mode[i] == MODE_HTTP && value.proxy_mode[i] == PROXY_MANUAL &&
            !valid_proxy(value.proxy[i])) {
            MessageBoxW(window, L"请输入 HTTP 代理的主机及端口，例如 proxy.example.com:8080。",
                        APP_NAME, MB_OK | MB_ICONWARNING);
            SetFocus(GetDlgItem(window, ID_PROXY_1 + i));
            return;
        }
    }
    value.font_size = dialog_font_size;
    StringCchCopyW(value.font_face, ARRAYSIZE(value.font_face), dialog_font.lfFaceName);
    value.font_weight = dialog_font.lfWeight;
    value.font_italic = dialog_font.lfItalic != 0;
    value.alert_enabled = IsDlgButtonChecked(window, ID_ALERT_ENABLED) == BST_CHECKED;
    value.alert_seconds = settings.alert_seconds;
    value.hide_units = IsDlgButtonChecked(window, ID_SHOW_UNITS) != BST_CHECKED;
    if (!read_number(window, ID_INTERVAL, MIN_INTERVAL, MAX_INTERVAL, &value.interval_ms) ||
        !read_number(window, ID_TIMEOUT, MIN_TIMEOUT, MAX_TIMEOUT, &value.timeout_ms) ||
        !read_number(window, ID_STATS, 1, MAX_STATS_SECONDS, &value.stats_seconds) ||
        (value.alert_enabled && !read_number(window, ID_ALERT_SECONDS, 1, MAX_ALERT_SECONDS,
                                             &value.alert_seconds))) return;

    BOOL enable = IsDlgButtonChecked(window, ID_STARTUP) == BST_CHECKED;
    BOOL was_enabled = startup_enabled();
    LSTATUS error = write_settings(&value);
    if (error == ERROR_SUCCESS && (enable || was_enabled)) {
        error = set_startup(enable);
        if (error != ERROR_SUCCESS) {
            if (write_settings(&settings) != ERROR_SUCCESS) {
                apply_settings(&value);
                MessageBoxW(window, L"探测设置已保存，但无法更新开机启动设置。", APP_NAME,
                            MB_OK | MB_ICONERROR);
                return;
            }
        }
    }
    if (error != ERROR_SUCCESS) {
        WCHAR message[100];
        StringCchPrintfW(message, ARRAYSIZE(message), L"无法保存设置（Windows 错误 %ld）。", (long)error);
        MessageBoxW(window, message, APP_NAME, MB_OK | MB_ICONERROR);
        return;
    }
    DestroyWindow(window);
    apply_settings(&value);
}

static LRESULT CALLBACK settings_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_CREATE:
        create_settings_controls(window);
        return 0;
    case DM_GETDEFID:
        return MAKELRESULT(IDOK, DC_HASDEFID);
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case ID_MODE:
        case ID_MODE_2:
        case ID_MODE_3:
            if (HIWORD(wparam) == CBN_SELCHANGE) update_proxy_fields(window, LOWORD(wparam) - ID_MODE);
            return 0;
        case ID_PROXY_MODE_1:
        case ID_PROXY_MODE_2:
        case ID_PROXY_MODE_3:
            if (HIWORD(wparam) == CBN_SELCHANGE) update_proxy_fields(window, LOWORD(wparam) - ID_PROXY_MODE_1);
            return 0;
        case ID_ALERT_ENABLED:
            EnableWindow(GetDlgItem(window, ID_ALERT_SECONDS),
                         IsDlgButtonChecked(window, ID_ALERT_ENABLED) == BST_CHECKED);
            return 0;
        case ID_FONT:
            select_panel_font(window);
            return 0;
        case ID_COLOR_1:
        case ID_COLOR_2:
        case ID_COLOR_3:
            select_color(window, LOWORD(wparam) - ID_COLOR_1);
            return 0;
        case IDOK:
            save_dialog(window);
            return 0;
        case IDCANCEL:
            DestroyWindow(window);
            return 0;
        }
        break;
    case WM_DESTROY:
        settings_window = NULL;
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static void show_settings(void)
{
    hide_hint();
    if (!settings_window) {
        DWORD style = WS_CAPTION | WS_SYSMENU;
        DWORD ex_style = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
        RECT rect = {0, 0, scale(500), scale(576)};
        AdjustWindowRectEx(&rect, style, FALSE, ex_style);
        RECT area = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        POINT cursor;
        if (GetCursorPos(&cursor)) {
            MONITORINFO screen = {.cbSize = sizeof(screen)};
            if (GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &screen))
                area = screen.rcWork;
        }
        int width = rect.right - rect.left, height = rect.bottom - rect.top;
        settings_window = CreateWindowExW(ex_style, L"TrayPing.Settings", L"TrayPing 设置", style,
            area.left + (area.right - area.left - width) / 2,
            area.top + (area.bottom - area.top - height) / 2, width, height,
            main_window, NULL, instance, NULL);
        if (!settings_window) return;
        refresh_text();
    }
    ShowWindow(settings_window, SW_SHOWNORMAL);
    SetForegroundWindow(settings_window);
}

static void tray_menu(HWND window)
{
    POINT position;
    if (!GetCursorPos(&position)) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, ID_TRAY_SETTINGS, L"设置…");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"退出");
    SetMenuDefaultItem(menu, ID_TRAY_SETTINGS, FALSE);
    SetForegroundWindow(window);
    UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                  position.x, position.y, 0, window, NULL);
    DestroyMenu(menu);
    PostMessageW(window, WM_NULL, 0, 0);
    if (command == ID_TRAY_SETTINGS) show_settings();
    if (command == ID_TRAY_EXIT) DestroyWindow(window);
}

static LRESULT CALLBACK status_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_ERASEBKGND) return 1;
    if (window == status_window) {
        switch (message) {
        case WM_MOUSEMOVE:
            if (!tracking_status) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_HOVER | TME_LEAVE, window, 350};
                tracking_status = TrackMouseEvent(&track);
            }
            return 0;
        case WM_MOUSEHOVER:
            show_hint();
            return 0;
        case WM_MOUSELEAVE:
            tracking_status = FALSE;
            hide_hint();
            return 0;
        case WM_SHOWWINDOW:
            if (!wparam && tracking_status) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_CANCEL | TME_HOVER | TME_LEAVE, window, 0};
                TrackMouseEvent(&track);
                tracking_status = FALSE;
            }
            break;
        case WM_NCDESTROY:
            tracking_status = FALSE;
            hide_hint();
            status_window = NULL;
            status_parent = NULL;
            break;
        case WM_LBUTTONUP:
            show_settings();
            return 0;
        case WM_RBUTTONUP:
            hide_hint();
            tray_menu(main_window);
            return 0;
        }
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static LRESULT CALLBACK main_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (taskbar_created && message == taskbar_created) {
        tray_added = FALSE;
        failed_taskbar = NULL;
        add_tray_icon();
        update_status_layout();
        return 0;
    }
    switch (message) {
    case TRAY_EVENT:
        switch (LOWORD(lparam)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            show_settings();
            break;
        case WM_LBUTTONUP:
            if (!tray_v4) show_settings();
            break;
        case WM_CONTEXTMENU:
        case WM_RBUTTONUP:
            if ((LOWORD(lparam) == WM_CONTEXTMENU) == tray_v4) tray_menu(window);
            break;
        }
        return 0;
    case WM_TIMER:
        poll_monitors();
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        update_status_layout();
        break;
    case WM_DESTROY:
        KillTimer(window, 1);
        if (status_window) DestroyWindow(status_window);
        if (tray_added) Shell_NotifyIconW(NIM_DELETE, &tray);
        for (int i = 0; i < TARGET_COUNT; ++i) {
            if (monitors[i].thread) CloseHandle(monitors[i].thread);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

int WINAPI wWinMain(HINSTANCE app, HINSTANCE previous, PWSTR command, int show)
{
    (void)previous;
    (void)command;
    (void)show;
    HANDLE singleton = CreateMutexW(NULL, FALSE, L"Local\\TrayPing.Application");
    if (!singleton) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleton);
        return 0;
    }

    WSADATA network;
    if (WSAStartup(MAKEWORD(2, 2), &network) != 0) {
        MessageBoxW(NULL, L"无法初始化 Windows 网络。", APP_NAME, MB_OK | MB_ICONERROR);
        CloseHandle(singleton);
        return 1;
    }
    instance = app;
    SetProcessDPIAware();
    ui_dpi = GetDpiForSystem();
    NONCLIENTMETRICSW metrics = {0};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
        ui_font = CreateFontIndirectW(&metrics.lfMessageFont);
    if (!ui_font) ui_font = GetStockObject(DEFAULT_GUI_FONT);
    read_settings();
    for (int i = 0; i < TARGET_COUNT; ++i) monitors[i].current = PROBE_PENDING;
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW settings_class = {0};
    settings_class.lpfnWndProc = settings_proc;
    settings_class.hInstance = app;
    settings_class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    settings_class.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    settings_class.lpszClassName = L"TrayPing.Settings";
    WNDCLASSW main_class = settings_class;
    main_class.lpfnWndProc = main_proc;
    main_class.lpszClassName = L"TrayPing.Main";
    WNDCLASSW status_class = settings_class;
    status_class.lpfnWndProc = status_proc;
    status_class.lpszClassName = STATUS_CLASS;
    status_class.hbrBackground = NULL;
    if (RegisterClassW(&main_class) && RegisterClassW(&settings_class) &&
        RegisterClassW(&status_class))
        main_window = CreateWindowExW(WS_EX_TOOLWINDOW, main_class.lpszClassName,
            APP_NAME, WS_POPUP, 0, 0, 0, 0, NULL, NULL, app, NULL);
    int exit_code = 1;
    if (main_window && SetTimer(main_window, 1, 50, NULL)) {
        create_hint();
        tray.cbSize = sizeof(tray);
        tray.hWnd = main_window;
        tray.uID = 1;
        tray.uCallbackMessage = TRAY_EVENT;
        StringCchCopyW(tray.szTip, ARRAYSIZE(tray.szTip), L"TrayPing · 设置");
        refresh_text();
        poll_monitors();
        MSG message;
        BOOL received;
        while ((received = GetMessageW(&message, NULL, 0, 0)) > 0) {
            if (!settings_window || !IsDialogMessageW(settings_window, &message)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        exit_code = received < 0 ? 1 : (int)message.wParam;
    } else {
        MessageBoxW(NULL, L"无法创建托盘程序窗口或定时器。", APP_NAME, MB_OK | MB_ICONERROR);
    }
    if (ui_font != GetStockObject(DEFAULT_GUI_FONT)) DeleteObject(ui_font);
    /* Process exit terminates any in-flight calls without blocking tray shutdown. */
    CloseHandle(singleton);
    return exit_code;
}
