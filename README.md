<p align="center"><a href="https://ko-fi.com/moalawi"><img src="https://img.shields.io/badge/Support%20me%20on%20Ko--fi-f57873?style=for-the-badge&logo=ko-fi&logoColor=white" alt="Support me on Ko-fi"></a></p>

<!-- SPDX-License-Identifier: MIT -->
# Shimmy

Native installer, uninstaller, and crash reporter library for Windows, Linux, and Android game ports.

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

## License

[MIT](LICENSE)
