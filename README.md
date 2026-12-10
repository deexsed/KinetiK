# KinetiK

Инфраструктура движка и инструментов для BTR: Build to Roll. Phase 0 даёт минимальные исполняемые цели и общую библиотеку C++23.

## Windows x64

Из x64 Native Tools Command Prompt, в корне проекта. В PATH нужны CMake 3.25+ и Ninja. Visual Studio устанавливает Ninja с компонентом C++ CMake Tools. Если команда `where ninja` его не находит, добавьте каталог `Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja` из установки Visual Studio в PATH текущей сессии.

```bat
cmake --preset windows-debug
cmake --build --preset windows-debug
ctest --preset windows-debug
```

Для RelWithDebInfo используйте `windows-dev` во всех трёх командах. Точка входа находится в `build/windows-debug/apps/sandbox/kinetik-sandbox.exe`, тест выполняет её напрямую.

## Linux x86-64

Из корня проекта с доступом к Docker Engine в режиме Linux containers. Сборка внутри контейнера использует те же CMake presets, запускает CTest в Release и под ASan/UBSan. Второй вызов запускает установленный бинарник в отдельном headless-образе без сети.

```sh
docker build --platform linux/amd64 -f deployment/linux/Dockerfile -t kinetik-server:phase0 .
docker run --rm --network none kinetik-server:phase0
```

Для нативной сборки с GCC 14, CMake 3.25+ и Ninja задайте один из двух presets во всех командах.

```sh
cmake --preset linux-server-release
cmake --build --preset linux-server-release
ctest --preset linux-server-release
```

Для запуска с санитайзерами используйте `linux-server-sanitize`.

[Политика платформ](docs/architecture/platform-policy.md) · [Границы модулей](docs/architecture/module-boundaries.md) · [Статус Phase 0](docs/roadmap/phase-0.md) · [Проверки Phase 1](docs/roadmap/phase-1.md)
