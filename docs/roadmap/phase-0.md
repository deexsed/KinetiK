# Phase 0 · Architecture and Repository Foundation

В репозитории есть CMake-пресеты для Windows x64 и Linux x86-64, минимальная библиотека `kinetik-core`, Windows Sandbox и headless Server. Архитектурные решения описаны в [ADR 0001](../adr/0001-foundation.md) и [ADR 0002](../adr/0002-engine-contracts.md).

Windows MSVC x64 проверен через CTest. Проверки текущих сборок и целевого Linux-образа фиксируются в [результатах Phase 1](phase-1.md).
