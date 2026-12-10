# Phase 2 · Engine Core & World

Работы с локально проверенными контрактами идут параллельно с оставшейся проверкой UDP вне LAN. Её статус отражён в [Phase 1](phase-1.md).

## Проверенные изменения

- **Диагностика и ошибки.** Windows Sandbox и Linux Dedicated Server используют общий UTF-8 вывод Engine Core. На Windows MSVC и Linux GCC 14 прошли `sandbox.startup` и `server.startup` соответственно. На Linux неверный аргумент и отсутствующий ресурс завершились с ненулевым кодом и диагностикой. [ADR 0006](../adr/0006-engine-diagnostics.md)
