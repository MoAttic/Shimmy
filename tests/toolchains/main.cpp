// SPDX-License-Identifier: MIT
// The C++ part of the toolchain probe: threads, exceptions and the C++ library.
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>

extern "C" int probe_part(char *out, size_t size, double value);

int main(int argc, char **)
{
    std::string said;
    std::thread worker([&] {
        char text[32];
        try {
            if (probe_part(text, sizeof text, argc * 2.0) < 0) {
                throw std::runtime_error("no text");
            }
            said = text;
        } catch (const std::exception &error) {
            said = error.what();
        }
    });
    worker.join();
    std::printf("toolchain probe: %s\n", said.c_str());
    return 0;
}
