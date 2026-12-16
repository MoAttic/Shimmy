/* SPDX-License-Identifier: MIT */
/* Windows crash capture and the pre-spawned helper.
 *
 * The unhandled exception filter composes one record into a static buffer and writes it with
 * CreateFileW and WriteFile. It never shows a dialog, never waits on another process and never
 * loads a module. The report dialog runs later in a healthy process: the next start, or the helper
 * that waits on the game's process handle. */
#if defined(_WIN32)

#ifndef UNICODE
#define UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy_crash_internal.h"
#include "shimmy_fs.h"

#include <windows.h>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN_SIGABRT 22

static struct {
    bool installed;
    bool in_helper;
    char pending_path[SHIMMY_CRASH_PATH_MAX];
    wchar_t pending_path_w[SHIMMY_CRASH_PATH_MAX];
    char header[4096];
    size_t header_len;
    char record[8192];
    LPTOP_LEVEL_EXCEPTION_FILTER prev_filter;
    void (*prev_abort)(int);
} g;

static volatile LONG g_busy;

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap)
        snprintf(err, cap, "%s", msg);
}

static int64_t unix_now(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (int64_t)((u.QuadPart - 116444736000000000ULL) / 10000000ULL);
}

static void write_record(const ShimmyCrashCapture *c)
{
    size_t n = shimmy_crash_compose_record(g.record, sizeof g.record, g.header, g.header_len, c);
    HANDLE h = CreateFileW(g.pending_path_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(h, g.record, (DWORD)n, &written, NULL);
    CloseHandle(h);
}

static LONG WINAPI on_exception(EXCEPTION_POINTERS *ep)
{
    if (InterlockedExchange(&g_busy, 1) != 0) {
        /* Another thread is writing the record and ends the process right after. */
        for (;;)
            Sleep(INFINITE);
    }
    ShimmyCrashCapture c;
    memset(&c, 0, sizeof c);
    c.time_unix = unix_now();
    c.thread_id = GetCurrentThreadId();
    if (ep && ep->ExceptionRecord) {
        const EXCEPTION_RECORD *r = ep->ExceptionRecord;
        c.seh_code = (uint32_t)r->ExceptionCode;
        c.seh_name = shimmy_crash_exception_name(c.seh_code);
        c.program_counter = (uint64_t)(uintptr_t)r->ExceptionAddress;
        c.has_program_counter = true;
        if ((r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
            r->NumberParameters >= 2)
            c.fault_address = (uint64_t)r->ExceptionInformation[1];
        else
            c.fault_address = c.program_counter;
    }
    write_record(&c);
    if (g.prev_filter) {
        LONG r = g.prev_filter(ep);
        if (r != EXCEPTION_CONTINUE_SEARCH)
            return r;
    }
    /* Ends the process with the exception code. No system dialog follows. */
    return EXCEPTION_EXECUTE_HANDLER;
}

static void on_abort(int sig)
{
    if (InterlockedExchange(&g_busy, 1) == 0) {
        ShimmyCrashCapture c;
        memset(&c, 0, sizeof c);
        c.time_unix = unix_now();
        c.thread_id = GetCurrentThreadId();
        c.signal = sig;
        c.signal_name = "SIGABRT";
        write_record(&c);
    }
    /* Returning lets the CRT finish abort() with its own exit code. */
}

static void os_text(char *os, size_t os_cap, char *arch, size_t arch_cap)
{
    snprintf(os, os_cap, "Windows");
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW *);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll) {
        FARPROC proc = GetProcAddress(ntdll, "RtlGetVersion");
        RtlGetVersionFn fn;
        memcpy(&fn, &proc, sizeof fn);
        OSVERSIONINFOW v;
        memset(&v, 0, sizeof v);
        v.dwOSVersionInfoSize = sizeof v;
        if (fn && fn(&v) == 0)
            snprintf(os, os_cap, "Windows %lu.%lu.%lu", (unsigned long)v.dwMajorVersion,
                     (unsigned long)v.dwMinorVersion, (unsigned long)v.dwBuildNumber);
    }
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    const char *a = "unknown";
    switch (si.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64:
        a = "x86_64";
        break;
    case PROCESSOR_ARCHITECTURE_INTEL:
        a = "x86";
        break;
#ifdef PROCESSOR_ARCHITECTURE_ARM64
    case PROCESSOR_ARCHITECTURE_ARM64:
        a = "aarch64";
        break;
#endif
    default:
        break;
    }
    snprintf(arch, arch_cap, "%s", a);
}

static bool spawn_helper(char *err, size_t err_cap)
{
    wchar_t exe[SHIMMY_CRASH_PATH_MAX];
    DWORD n = GetModuleFileNameW(NULL, exe, SHIMMY_CRASH_PATH_MAX);
    if (n == 0 || n >= SHIMMY_CRASH_PATH_MAX) {
        set_err(err, err_cap, "crash: cannot read the executable path for the helper");
        return false;
    }
    HANDLE self = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &self, SYNCHRONIZE, TRUE, 0)) {
        set_err(err, err_cap, "crash: cannot share the process handle with the helper");
        return false;
    }
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &attr_size);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = (LPPROC_THREAD_ATTRIBUTE_LIST)HeapAlloc(GetProcessHeap(), 0, attr_size);
    if (!attrs || !InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size)) {
        if (attrs)
            HeapFree(GetProcessHeap(), 0, attrs);
        CloseHandle(self);
        set_err(err, err_cap, "crash: cannot prepare the helper handle list");
        return false;
    }
    /* Only the one process handle is inherited, never the game's other handles. */
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &self, sizeof self, NULL, NULL);

    wchar_t cmd[SHIMMY_CRASH_PATH_MAX + 128];
    _snwprintf(cmd, sizeof cmd / sizeof cmd[0], L"\"%ls\" " L"--shimmy-crash-helper" L" %llu %lu", exe,
               (unsigned long long)(uintptr_t)self, (unsigned long)GetCurrentProcessId());
    cmd[sizeof cmd / sizeof cmd[0] - 1] = L'\0';

    STARTUPINFOEXW si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof si;
    si.lpAttributeList = attrs;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    BOOL ok = CreateProcessW(exe, cmd, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL,
                             &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrs);
    HeapFree(GetProcessHeap(), 0, attrs);
    CloseHandle(self);
    if (!ok) {
        set_err(err, err_cap, "crash: cannot start the helper");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool shimmy_crash_install(const ShimmyCrashConfig *cfg, char *err, size_t err_cap)
{
    if (g.in_helper) {
        set_err(err, err_cap, "crash: the helper never installs a second capture");
        return false;
    }
    if (g.installed) {
        set_err(err, err_cap, "crash: capture is already installed");
        return false;
    }
    if (!cfg || !cfg->desc || !cfg->crash_dir || !cfg->crash_dir[0]) {
        set_err(err, err_cap, "crash: missing descriptor or crash folder");
        return false;
    }
    if (!shimmy_desktop_mkdir_p(cfg->crash_dir, err, err_cap))
        return false;
    char name[64];
    snprintf(name, sizeof name, SHIMMY_CRASH_PENDING_PREFIX "%lu" SHIMMY_CRASH_PENDING_SUFFIX,
             (unsigned long)GetCurrentProcessId());
    if (!shimmy_fs_join(g.pending_path, sizeof g.pending_path, cfg->crash_dir, name) ||
        MultiByteToWideChar(CP_UTF8, 0, g.pending_path, -1, g.pending_path_w, SHIMMY_CRASH_PATH_MAX) <= 0) {
        set_err(err, err_cap, "crash: crash folder path is too long");
        return false;
    }
    char os[SHIMMY_CRASH_FIELD_MAX];
    char arch[32];
    os_text(os, sizeof os, arch, sizeof arch);
    char exe[SHIMMY_CRASH_PATH_MAX] = "";
    shimmy_paths_binary_path(exe, sizeof exe);
    g.header_len = shimmy_crash_build_header(cfg->desc, "windows", os, arch, exe, (uint64_t)GetCurrentProcessId(),
                                             (uint64_t)(uintptr_t)GetModuleHandleW(NULL), g.header, sizeof g.header);
    if (g.header_len == 0) {
        set_err(err, err_cap, "crash: record header does not fit");
        return false;
    }
    /* A stack overflow runs the filter on the overflowed thread, so keep room for it. */
    ULONG guarantee = 64 * 1024;
    SetThreadStackGuarantee(&guarantee);
    g.prev_filter = SetUnhandledExceptionFilter(on_exception);
    g.prev_abort = signal(SIGABRT, on_abort);
    g.installed = true;
    if (cfg->present == SHIMMY_CRASH_PRESENT_HELPER && !spawn_helper(err, err_cap))
        fprintf(stderr, "shimmy: %s. The report shows on the next start instead.\n", err ? err : "helper failed");
    return true;
}

void shimmy_crash_uninstall(void)
{
    if (!g.installed)
        return;
    SetUnhandledExceptionFilter(g.prev_filter);
    signal(SIGABRT, g.prev_abort ? g.prev_abort : SIG_DFL);
    g.installed = false;
    g.pending_path[0] = '\0';
    g.pending_path_w[0] = L'\0';
}

const char *shimmy_crash_pending_path(void)
{
    return g.pending_path;
}

int shimmy_crash_helper_main(int argc, char **argv, const ShimmyCrashConfig *cfg)
{
    if (argc < 4 || !argv || !argv[1] || strcmp(argv[1], SHIMMY_CRASH_HELPER_FLAG) != 0)
        return -1;
    g.in_helper = true;
    char *end = NULL;
    unsigned long long hv = strtoull(argv[2], &end, 10);
    if (!end || *end || hv == 0) {
        fprintf(stderr, "shimmy: crash helper got a bad handle argument\n");
        return 2;
    }
    HANDLE game = (HANDLE)(uintptr_t)hv;
    /* Blocks until the game process ends for any reason. No timer is involved. */
    WaitForSingleObject(game, INFINITE);
    CloseHandle(game);
    if (!cfg)
        return 0;
    shimmy_crash_check_pending(cfg);
    return 0;
}

#endif
