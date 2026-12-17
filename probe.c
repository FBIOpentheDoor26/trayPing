#ifndef UNICODE
#define UNICODE
#endif
#include "probe.h"
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <winhttp.h>
#include <strsafe.h>
#include <wchar.h>

typedef struct {
    WCHAR host[TARGET_LENGTH];
    WCHAR path[2 * TARGET_LENGTH];
    INTERNET_PORT port;
    BOOL secure;
} Endpoint;

static BOOL parse_target(const WCHAR *target, Endpoint *endpoint)
{
    WCHAR url[TARGET_LENGTH + 16];
    URL_COMPONENTS parts = {0};
    if (!*target || wcspbrk(target, L" \t\r\n")) return FALSE;
    if (FAILED(StringCchPrintfW(url, ARRAYSIZE(url), L"%ls%ls",
            wcsstr(target, L"://") ? L"" : L"https://", target))) return FALSE;

    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = (DWORD)-1;
    parts.dwHostNameLength = (DWORD)-1;
    parts.dwUserNameLength = (DWORD)-1;
    parts.dwPasswordLength = (DWORD)-1;
    parts.dwUrlPathLength = (DWORD)-1;
    parts.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(url, 0, 0, &parts) ||
        (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS) ||
        !parts.dwHostNameLength || parts.dwUserNameLength || parts.dwPasswordLength) return FALSE;
    if (FAILED(StringCchCopyNW(endpoint->host, ARRAYSIZE(endpoint->host),
                              parts.lpszHostName, parts.dwHostNameLength))) return FALSE;
    if (parts.dwUrlPathLength) {
        if (FAILED(StringCchCopyNW(endpoint->path, ARRAYSIZE(endpoint->path),
                                  parts.lpszUrlPath, parts.dwUrlPathLength))) return FALSE;
    } else {
        StringCchCopyW(endpoint->path, ARRAYSIZE(endpoint->path), L"/");
    }
    if (parts.dwExtraInfoLength &&
        FAILED(StringCchCatNW(endpoint->path, ARRAYSIZE(endpoint->path),
                             parts.lpszExtraInfo, parts.dwExtraInfoLength))) return FALSE;
    WCHAR *fragment = wcschr(endpoint->path, L'#');
    if (fragment) *fragment = L'\0';
    endpoint->secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    endpoint->port = parts.nPort;
    return TRUE;
}

BOOL valid_target(const WCHAR *target)
{
    Endpoint endpoint;
    return parse_target(target, &endpoint);
}

BOOL valid_proxy(const WCHAR *proxy)
{
    const WCHAR *port = wcsrchr(proxy, L':');
    if (!port || port == proxy || wcspbrk(proxy, L"/\\@;= \t\r\n?#")) return FALSE;
    if (*proxy == L'[') {
        WCHAR address[PROXY_LENGTH];
        IN6_ADDR parsed;
        if (port <= proxy + 2 || port[-1] != L']' ||
            FAILED(StringCchCopyNW(address, ARRAYSIZE(address), proxy + 1, port - proxy - 2)) ||
            InetPtonW(AF_INET6, address, &parsed) != 1) return FALSE;
    } else if (wcschr(proxy, L':') != port || wcspbrk(proxy, L"[]")) {
        return FALSE;
    }
    ++port;
    unsigned number = 0;
    while (*port >= L'0' && *port <= L'9') {
        number = number * 10 + (*port++ - L'0');
        if (number > 65535) return FALSE;
    }
    return !*port && number > 0;
}

static int http_ping(const Settings *settings, int row, const Endpoint *endpoint)
{
    HINTERNET session = NULL, connection = NULL, request = NULL;
    DWORD access = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    const WCHAR *proxy = WINHTTP_NO_PROXY_NAME;
    int result = PROBE_ERROR;
    DWORD redirect = WINHTTP_DISABLE_REDIRECTS;
    DWORD timeout = settings->timeout_ms;
    LARGE_INTEGER frequency, start;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);

    if (settings->proxy_mode[row] == PROXY_DIRECT) access = WINHTTP_ACCESS_TYPE_NO_PROXY;
    if (settings->proxy_mode[row] == PROXY_MANUAL) {
        access = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        proxy = settings->proxy[row];
    }
    session = WinHttpOpen(L"TrayPing/1.0", access, proxy, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session || !WinHttpSetTimeouts(session, timeout, timeout, timeout, timeout)) goto failed;
    connection = WinHttpConnect(session, endpoint->host, endpoint->port, 0);
    if (!connection) goto failed;
    request = WinHttpOpenRequest(connection, L"HEAD", endpoint->path, NULL, WINHTTP_NO_REFERER,
                                 WINHTTP_DEFAULT_ACCEPT_TYPES, endpoint->secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request ||
        !WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &redirect, sizeof(redirect)) ||
        !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, NULL)) goto failed;
    DWORD status, status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                             WINHTTP_NO_HEADER_INDEX)) goto failed;
    if (status != 407) {
        LARGE_INTEGER end;
        QueryPerformanceCounter(&end);
        LONGLONG elapsed = (end.QuadPart - start.QuadPart) * 1000 / frequency.QuadPart;
        result = elapsed >= timeout ? PROBE_TIMEOUT : (int)elapsed;
    }
    goto cleanup;

failed:
    if (GetLastError() == ERROR_WINHTTP_TIMEOUT) result = PROBE_TIMEOUT;
cleanup:
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    return result;
}

static int icmp_ping(const Settings *settings, Endpoint *endpoint)
{
    ADDRINFOW hints = {0}, *addresses = NULL;
    WCHAR *host = endpoint->host;
    size_t length = wcslen(host);
    if (length > 2 && host[0] == L'[' && host[length - 1] == L']') {
        host[length - 1] = L'\0';
        ++host;
    }
    ULONGLONG start = GetTickCount64();
    if (GetAddrInfoW(host, NULL, &hints, &addresses) != 0) return PROBE_ERROR;
    ADDRINFOW *address = addresses;
    /* Prefer IPv4 when a host publishes both families. */
    for (ADDRINFOW *candidate = addresses; candidate; candidate = candidate->ai_next) {
        if (candidate->ai_family == AF_INET) {
            address = candidate;
            break;
        }
    }
    int result = PROBE_ERROR;
    ULONGLONG elapsed = GetTickCount64() - start;
    if (elapsed >= settings->timeout_ms) {
        result = PROBE_TIMEOUT;
    } else if (address && (address->ai_family == AF_INET || address->ai_family == AF_INET6)) {
        BOOL ipv4 = address->ai_family == AF_INET;
        HANDLE handle = ipv4 ? IcmpCreateFile() : Icmp6CreateFile();
        if (handle != INVALID_HANDLE_VALUE) {
            char payload[] = "TrayPing";
            union {
                ICMP_ECHO_REPLY v4;
                ICMPV6_ECHO_REPLY v6;
                BYTE bytes[256];
            } reply;
            DWORD count;
            DWORD timeout = settings->timeout_ms - (DWORD)elapsed;
            if (ipv4) {
                const SOCKADDR_IN *destination = (const SOCKADDR_IN *)address->ai_addr;
                count = IcmpSendEcho(handle, destination->sin_addr.s_addr, payload, sizeof(payload),
                                     NULL, &reply, sizeof(reply), timeout);
            } else {
                SOCKADDR_IN6 source = {0};
                source.sin6_family = AF_INET6;
                count = Icmp6SendEcho2(handle, NULL, NULL, NULL, &source,
                                       (SOCKADDR_IN6 *)address->ai_addr, payload, sizeof(payload),
                                       NULL, &reply, sizeof(reply), timeout);
            }
            DWORD status = count ? (ipv4 ? reply.v4.Status : reply.v6.Status) : GetLastError();
            if (count && status == IP_SUCCESS)
                result = (int)(ipv4 ? reply.v4.RoundTripTime : reply.v6.RoundTripTime);
            else if (status == IP_REQ_TIMED_OUT) result = PROBE_TIMEOUT;
            IcmpCloseHandle(handle);
        }
    }
    FreeAddrInfoW(addresses);
    return result;
}

int measure_ping(const Settings *settings, int row)
{
    Endpoint endpoint;
    if (!parse_target(settings->target[row], &endpoint)) return PROBE_ERROR;
    if (settings->mode[row] == MODE_HTTP) return http_ping(settings, row, &endpoint);
    return icmp_ping(settings, &endpoint);
}
