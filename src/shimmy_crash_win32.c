/* SPDX-License-Identifier: MIT */
/* Windows crash capture and the pre-spawned helper.
 *
 * Normal execution has zero debug instrumentation and zero runtime overhead. Inside the unhandled
 * exception filter only, CPU registers, top stack words, native backtrace, and loaded modules are
 * collected into static buffers and written with CreateFileW and WriteFile. It never shows a
 * dialog, never waits on another process and never loads a module. */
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
#include "shimmy_format.h"

#include <windows.h>
#include <tlhelp32.h>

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
    char record[32768];
    ShimmyCrashCapture capture;
    LPTOP_LEVEL_EXCEPTION_FILTER prev_filter;
    void (*prev_abort)(int);
} g;

static volatile LONG g_busy;

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap)
        shimmy_format_clip(err, cap, "%s", msg);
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

static void add_reg(ShimmyCrashCapture *c, const char *name, uint64_t value)
{
    if (c->register_count >= SHIMMY_CRASH_MAX_REGISTERS || !name)
        return;
    ShimmyCrashRegister *r = &c->registers[c->register_count++];
    size_t i = 0;
    while (i + 1 < sizeof r->name && name[i] != '\0') {
        r->name[i] = name[i];
        ++i;
    }
    r->name[i] = '\0';
    r->value = value;
}

static void append_bt_frame(ShimmyCrashCapture *c, uint64_t addr)
{
    if (c->backtrace_count >= SHIMMY_CRASH_MAX_BACKTRACE)
        return;
    if (c->backtrace_count > 0 && c->backtrace[c->backtrace_count - 1].address == addr)
        return;
    shimmy_crash_resolve_address(addr, c->modules, c->module_count, &c->backtrace[c->backtrace_count++]);
}

size_t shimmy_crash_collect_modules(ShimmyCrashModule *out_modules, size_t max_modules)
{
    if (!out_modules || max_modules == 0)
        return 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    MODULEENTRY32W me;
    memset(&me, 0, sizeof me);
    me.dwSize = sizeof me;
    size_t count = 0;
    if (Module32FirstW(snap, &me)) {
        do {
            if (count >= max_modules)
                break;
            ShimmyCrashModule *m = &out_modules[count];
            memset(m, 0, sizeof *m);
            int n = WideCharToMultiByte(CP_UTF8, 0, me.szModule, -1, m->name, (int)sizeof m->name, NULL, NULL);
            if (n <= 0) {
                m->name[0] = '\0';
                continue;
            }
            m->name[sizeof m->name - 1] = '\0';
            m->base = (uint64_t)(uintptr_t)me.modBaseAddr;
            m->size = (uint64_t)me.modBaseSize;
            count++;
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return count;
}

size_t shimmy_crash_capture_backtrace(uint64_t *out_addrs, size_t max_frames)
{
    if (!out_addrs || max_frames == 0)
        return 0;
    if (max_frames > SHIMMY_CRASH_MAX_BACKTRACE)
        max_frames = SHIMMY_CRASH_MAX_BACKTRACE;
    PVOID frames[SHIMMY_CRASH_MAX_BACKTRACE];
    USHORT n = CaptureStackBackTrace(0, (DWORD)max_frames, frames, NULL);
    size_t count = (size_t)n;
    if (count > max_frames)
        count = max_frames;
    for (size_t i = 0; i < count; ++i)
        out_addrs[i] = (uint64_t)(uintptr_t)frames[i];
    return count;
}

static void capture_registers_from_context(const CONTEXT *ctx, ShimmyCrashCapture *c)
{
    if (!ctx)
        return;
#if defined(_M_X64) || defined(__x86_64__)
    if (!c->has_program_counter) {
        c->program_counter = (uint64_t)ctx->Rip;
        c->has_program_counter = true;
    }
    c->stack_pointer = (uint64_t)ctx->Rsp;
    c->has_stack_pointer = true;
    add_reg(c, "RIP", (uint64_t)ctx->Rip);
    add_reg(c, "RSP", (uint64_t)ctx->Rsp);
    add_reg(c, "RBP", (uint64_t)ctx->Rbp);
    add_reg(c, "RFLAGS", (uint64_t)ctx->EFlags);
    add_reg(c, "RAX", (uint64_t)ctx->Rax);
    add_reg(c, "RBX", (uint64_t)ctx->Rbx);
    add_reg(c, "RCX", (uint64_t)ctx->Rcx);
    add_reg(c, "RDX", (uint64_t)ctx->Rdx);
    add_reg(c, "RSI", (uint64_t)ctx->Rsi);
    add_reg(c, "RDI", (uint64_t)ctx->Rdi);
    add_reg(c, "R8", (uint64_t)ctx->R8);
    add_reg(c, "R9", (uint64_t)ctx->R9);
    add_reg(c, "R10", (uint64_t)ctx->R10);
    add_reg(c, "R11", (uint64_t)ctx->R11);
    add_reg(c, "R12", (uint64_t)ctx->R12);
    add_reg(c, "R13", (uint64_t)ctx->R13);
    add_reg(c, "R14", (uint64_t)ctx->R14);
    add_reg(c, "R15", (uint64_t)ctx->R15);
#elif defined(_M_ARM64) || defined(__aarch64__)
    static const char *const k_xnames[29] = {
        "X0",  "X1",  "X2",  "X3",  "X4",  "X5",  "X6",  "X7",  "X8",  "X9",  "X10",
        "X11", "X12", "X13", "X14", "X15", "X16", "X17", "X18", "X19", "X20", "X21",
        "X22", "X23", "X24", "X25", "X26", "X27", "X28"};
    if (!c->has_program_counter) {
        c->program_counter = (uint64_t)ctx->Pc;
        c->has_program_counter = true;
    }
    c->stack_pointer = (uint64_t)ctx->Sp;
    c->has_stack_pointer = true;
    add_reg(c, "PC", (uint64_t)ctx->Pc);
    add_reg(c, "LR", (uint64_t)ctx->Lr);
    add_reg(c, "SP", (uint64_t)ctx->Sp);
    add_reg(c, "CPSR", (uint64_t)ctx->Cpsr);
    for (size_t i = 0; i < 29; ++i)
        add_reg(c, k_xnames[i], (uint64_t)ctx->X[i]);
    add_reg(c, "X29", (uint64_t)ctx->Fp);
    add_reg(c, "X30", (uint64_t)ctx->Lr);
#elif defined(_M_IX86) || defined(__i386__)
    if (!c->has_program_counter) {
        c->program_counter = (uint64_t)ctx->Eip;
        c->has_program_counter = true;
    }
    c->stack_pointer = (uint64_t)ctx->Esp;
    c->has_stack_pointer = true;
    add_reg(c, "EIP", (uint64_t)ctx->Eip);
    add_reg(c, "ESP", (uint64_t)ctx->Esp);
    add_reg(c, "EBP", (uint64_t)ctx->Ebp);
    add_reg(c, "EFLAGS", (uint64_t)ctx->EFlags);
    add_reg(c, "EAX", (uint64_t)ctx->Eax);
    add_reg(c, "EBX", (uint64_t)ctx->Ebx);
    add_reg(c, "ECX", (uint64_t)ctx->Ecx);
    add_reg(c, "EDX", (uint64_t)ctx->Edx);
    add_reg(c, "ESI", (uint64_t)ctx->Esi);
    add_reg(c, "EDI", (uint64_t)ctx->Edi);
#else
    (void)c;
#endif
}

static void capture_stack_words_win32(ShimmyCrashCapture *c)
{
    if (!c->has_stack_pointer || c->stack_pointer < 4096u)
        return;
    uintptr_t words[SHIMMY_CRASH_MAX_STACK_WORDS];
    size_t got_words = 0;
    SIZE_T got_bytes = 0;
    HANDLE self = GetCurrentProcess();

    if (ReadProcessMemory(self, (LPCVOID)(uintptr_t)c->stack_pointer, words, sizeof words, &got_bytes) &&
        got_bytes >= sizeof(uintptr_t)) {
        got_words = (size_t)(got_bytes / sizeof(uintptr_t));
    } else {
        for (size_t i = 0; i < SHIMMY_CRASH_MAX_STACK_WORDS; ++i) {
            uintptr_t w = 0;
            SIZE_T wb = 0;
            LPCVOID addr = (LPCVOID)(uintptr_t)(c->stack_pointer + (uint64_t)(i * sizeof(uintptr_t)));
            if (!ReadProcessMemory(self, addr, &w, sizeof w, &wb) || wb != sizeof w)
                break;
            words[got_words++] = w;
        }
    }

    for (size_t i = 0; i < got_words && i < SHIMMY_CRASH_MAX_STACK_WORDS; ++i) {
        shimmy_crash_resolve_address((uint64_t)words[i], c->modules, c->module_count, &c->stack_words[i]);
        c->stack_word_count++;
    }
}

static void capture_backtrace_from_context_win32(const CONTEXT *orig_ctx, ShimmyCrashCapture *c)
{
    if (orig_ctx) {
#if defined(_M_X64) || defined(__x86_64__)
        CONTEXT ctx = *orig_ctx;
        HANDLE self = GetCurrentProcess();
        for (size_t i = 0; i < SHIMMY_CRASH_MAX_BACKTRACE; ++i) {
            append_bt_frame(c, (uint64_t)ctx.Rip);
            DWORD64 img_base = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &img_base, NULL);
            if (fn) {
                PVOID handler_data = NULL;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, img_base, ctx.Rip, fn, &ctx, &handler_data, &establisher, NULL);
            } else {
                /* Leaf function or NULL function pointer jump (RIP=0): pop return address from [RSP]. */
                DWORD64 ret_addr = 0;
                SIZE_T got = 0;
                if (ctx.Rsp < 4096u ||
                    !ReadProcessMemory(self, (LPCVOID)(uintptr_t)ctx.Rsp, &ret_addr, sizeof ret_addr, &got) ||
                    got != sizeof ret_addr || ret_addr == 0) {
                    break;
                }
                ctx.Rip = ret_addr;
                ctx.Rsp += 8;
            }
            if (ctx.Rip == 0)
                break;
        }
#elif defined(_M_ARM64) || defined(__aarch64__)
        CONTEXT ctx = *orig_ctx;
        for (size_t i = 0; i < SHIMMY_CRASH_MAX_BACKTRACE; ++i) {
            append_bt_frame(c, (uint64_t)ctx.Pc);
            ULONG_PTR img_base = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Pc, &img_base, NULL);
            if (fn) {
                PVOID handler_data = NULL;
                ULONG_PTR establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, img_base, ctx.Pc, fn, &ctx, &handler_data, &establisher, NULL);
            } else {
                if (ctx.Lr == 0 || ctx.Lr == ctx.Pc)
                    break;
                ctx.Pc = ctx.Lr;
                ctx.Lr = 0;
            }
            if (ctx.Pc == 0)
                break;
        }
#else
        if (c->has_program_counter)
            append_bt_frame(c, c->program_counter);
#endif
    }

    if (c->backtrace_count <= 1) {
        uint64_t raw[SHIMMY_CRASH_MAX_BACKTRACE];
        size_t n = shimmy_crash_capture_backtrace(raw, SHIMMY_CRASH_MAX_BACKTRACE);
        for (size_t i = 0; i < n && c->backtrace_count < SHIMMY_CRASH_MAX_BACKTRACE; ++i)
            append_bt_frame(c, raw[i]);
    }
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
    ShimmyCrashCapture *c = &g.capture;
    memset(c, 0, sizeof *c);
    c->time_unix = unix_now();
    c->thread_id = GetCurrentThreadId();
    if (ep && ep->ExceptionRecord) {
        const EXCEPTION_RECORD *r = ep->ExceptionRecord;
        c->seh_code = (uint32_t)r->ExceptionCode;
        c->seh_name = shimmy_crash_exception_name(c->seh_code);
        c->program_counter = (uint64_t)(uintptr_t)r->ExceptionAddress;
        c->has_program_counter = true;
        if ((r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
            r->NumberParameters >= 2)
            c->fault_address = (uint64_t)r->ExceptionInformation[1];
        else
            c->fault_address = c->program_counter;
    }
    if (ep && ep->ContextRecord)
        capture_registers_from_context(ep->ContextRecord, c);
    c->module_count = shimmy_crash_collect_modules(c->modules, SHIMMY_CRASH_MAX_MODULES);
    capture_stack_words_win32(c);
    capture_backtrace_from_context_win32(ep ? ep->ContextRecord : NULL, c);

    write_record(c);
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
        ShimmyCrashCapture *c = &g.capture;
        memset(c, 0, sizeof *c);
        c->time_unix = unix_now();
        c->thread_id = GetCurrentThreadId();
        c->signal = sig;
        c->signal_name = "SIGABRT";
        c->module_count = shimmy_crash_collect_modules(c->modules, SHIMMY_CRASH_MAX_MODULES);
        capture_backtrace_from_context_win32(NULL, c);
        write_record(c);
    }
    /* Returning lets the CRT finish abort() with its own exit code. */
}

static void os_text(char *os, size_t os_cap, char *arch, size_t arch_cap)
{
    shimmy_format_clip(os, os_cap, "Windows");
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
            shimmy_format_clip(os, os_cap, "Windows %lu.%lu.%lu", (unsigned long)v.dwMajorVersion,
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
    shimmy_format_clip(arch, arch_cap, "%s", a);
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
    shimmy_format_clip(name, sizeof name, SHIMMY_CRASH_PENDING_PREFIX "%lu" SHIMMY_CRASH_PENDING_SUFFIX,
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
    g.header_len = shimmy_crash_build_header(cfg->desc, cfg->build_commit, "windows", os, arch, exe,
                                             (uint64_t)GetCurrentProcessId(),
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
        (void)fprintf(stderr, "%s. The report shows on the next start instead.\n", err ? err : "helper failed");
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
        (void)fprintf(stderr, "crash helper got a bad handle argument\n");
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
