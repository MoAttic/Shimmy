// SPDX-License-Identifier: MIT
// A shared library that carries the C++ runtime, as the library of an Android game does.
#include <mutex>
#include <stdexcept>
#include <string>

#if defined(_WIN32)
#define PROBE_EXPORT __declspec(dllexport)
#else
#define PROBE_EXPORT __attribute__((visibility("default")))
#endif

extern "C" PROBE_EXPORT int probe_shared(const char *text)
{
    static std::mutex lock;
    const std::lock_guard<std::mutex> held(lock);
    try {
        return std::stoi(text);
    } catch (const std::logic_error &) {
        return -1;
    }
}
