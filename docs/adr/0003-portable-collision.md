# ADR 0003 · Переносимый ресурс коллизии Phase 1

**Статус** Эксперимент. Windows Forge и Windows Runtime проверены. Прогон Linux на том же артефакте ожидает проверки.

## Контракт

Windows Forge принимает небольшой JSON-документ с `schemaVersion`, UUID карты `mapId` и массивом `boxes`. У каждой статической коробки есть UUID `id`, центр `center`, положительные полуразмеры `halfExtents` и единичный кватернион `rotation`. Координаты заданы в метрах с Y вверх, порядок кватерниона — XYZW. Нижний регистр UUID единообразен в исходнике и диагностике. Forge проверяет схему, дубликаты полей и UUID, конечность значений и пределы компонентов. `roundtrip` перечитывает выходной JSON и сравнивает типизированные данные с исходными перед публикацией.

Команда `compile` выпускает ресурс `.kcol` версии 1. Загрузчик читает поля явно. Граница составляет 4 096 коробок на артефакт.

| Поле | Размер и представление |
| --- | --- |
| Magic | 4 байта `KCOL` |
| Версия | `uint32` little-endian, значение `1` |
| Ревизия | 32 байта BLAKE3 от всех последующих байтов |
| UUID карты | 16 байт в порядке пар цифр текстового UUID |
| Число коробок | `uint32` little-endian, от 1 до 4 096 |
| Коробки | По 56 байт, UUID (16), центр (3 × binary32), полуразмеры (3 × binary32), кватернион XYZW (4 × binary32). Числа little-endian, ноль имеет положительный знак. Записи отсортированы по UUID. |

Ревизия описывает канонические данные коллизии. Windows Forge и потребители используют одни правила валидации. Загрузчик проверяет версию, предел размера, BLAKE3, соответствие длины числу записей, порядок ID и геометрию. Windows и Linux независимо восстанавливают Jolt BoxShape из проверенных параметров. BLAKE3 выявляет повреждение. Происхождение артефакта проверяется на уровне публикации.

## Сборка и границы решения

- BLAKE3 1.8.2 использует переносимый C backend, закреплённый по Git SHA. Реализация доступна под CC0-1.0, Apache-2.0 или Apache-2.0 с LLVM exception. [Реализация BLAKE3](https://github.com/BLAKE3-team/BLAKE3/tree/1.8.2/c)
- nlohmann/json 3.12.0 (MIT) закреплён по SHA-256 релизного архива и компилируется только в Windows Forge. Runtime декодирует `.kcol` и остаётся независимым от исходной JSON-схемы. [Релиз nlohmann/json](https://github.com/nlohmann/json/releases/tag/v3.12.0)
- Эксперимент покрывает статические коробки с поворотом. Полная схема карты с разбиением по слоям, prefab, mesh collision, `.kmap` и KPAK проверяется на этапах, где эти данные нужны.

## Воспроизведение

Из Windows-сборки запустить `kinetik-forge-collision roundtrip tests/collision/barrier.map.json <roundtrip.json>` и `kinetik-forge-collision compile tests/collision/barrier.map.json <barrier.kcol>`. В Windows и Linux выполнить `kinetik-collision-check <barrier.kcol> <revision>`. Dedicated Server принимает тот же файл через `kinetik-game-server --collision <barrier.kcol>`.

На MSVC 19.51.36260 x64 (RelWithDebInfo) прошли `collision.codec`, `collision.source-roundtrip`, `collision.windows-forge` и `collision.load-forge`. Ревизия `fa874394419ed7982174ed2049a1874ced842a44cfd548da6fd9a8587d80d0c0`. SHA-256 файла `65f98332a205ea81321b780b271e8ec70f33b22f3dc263b0e6777df03a37f1ff` повторился при повторной компиляции. Jolt вернул попадания в `(4, 1, 0)`, `(5, 1, 0)` и `(0, 0, 0)`. Луч над препятствием промахнулся. Версия 2, изменённый байт, укороченный заголовок, усечённый файл и лишний байт отклонены.
