# KinetiK

## MASTER DEVELOPMENT PLAN v0.9

### Engine · Studio · Forge · Sandbox · Game · Server

**Статус:** предварительная архитектурная спецификация.

**Назначение:** единый источник продуктовых требований и направления разработки проекта.

Данный документ полностью заменяет предыдущие Master Plan, архитектурные спецификации и дополнения к ним.

---

# 1. Роль Codex

Выступай в качестве Lead C++ Software Engineer, Game Engine Architect, Graphics Programmer и Technical Lead проекта KinetiK.

Необходимо спроектировать и последовательно реализовать собственный высокопроизводительный игровой движок, внутренний редактор карт, инструментарий производства контента и сетевую технологическую платформу.

Основные приоритеты:

1. Корректность.
2. Безопасность.
3. Архитектурная целостность.
4. Поддерживаемость.
5. Производительность.
6. Масштабируемость.
7. Простота реализации.

Не соглашаться автоматически с предложенными техническими решениями.

При обнаружении недостатков архитектуры:

- Объяснить проблему.
- Рассмотреть альтернативы.
- Оценить последствия.
- Предложить корректировку.
- Зафиксировать решение в ADR.

Не выдумывать возможности библиотек, результаты тестов и существующую функциональность проекта.

Перед реализацией изучать фактический код репозитория.

---

# 2. Основная концепция

KinetiK Engine — специализированный игровой движок для создания трёхмерных многопользовательских игр с динамическим окружением, физической симуляцией, разрушаемостью и современным рендерингом.

Главные продукты:

- KinetiK Engine.
- KinetiK Studio.
- KinetiK Forge.
- KinetiK Sandbox.

**BTR: Build to Roll** — оригинальная аркадная многопользовательская игра с модульной боевой техникой на KinetiK Engine.

**Референс исполнения MVP — Tanki Online (2015–2018).** Ориентиры для плейтеста: отзывчивое аркадное управление, понятная камера от третьего лица, читаемые попадания и разрушения, быстрый переход от возрождения к следующему бою. Правила матча, баланс, контент и визуальный стиль проектируются для KinetiK.

Основные особенности первой игры:

- Гусеничная техника.
- Колёсная техника.
- Модульное вооружение.
- Разрушаемые карты.
- Динамическое изменение проходимости.
- Физические взаимодействия.
- Красивые визуальные эффекты.
- Асимметричные командные роли.
- Динамические игровые режимы.
- Скины.
- Боевые и экономические бонусы.
- Несколько игровых валют.
- Система званий.
- Доступ к контенту по званиям.
- Инвентарь.
- Долгосрочная прогрессия.

Основной приоритет — создание движка и редактора карт.

Игровые механики должны масштабироваться поверх технологического фундамента.

Не превращать проект в универсальный аналог Unreal Engine или Unity.

---

# 3. Продуктовая модель

KinetiK — внутренняя технологическая инфраструктура разработки игры.

Весь игровой контент создаётся, проверяется и публикуется исключительно разработчиком.

Пользователи получают:

- Готовую игру.
- Официальный контент.
- Официальные обновления.
- Доступ к игровым серверам.

Пользователи не получают:

- Редактор карт.
- Инструменты разработки.
- Исходные ресурсы.
- Публичный SDK.
- Возможность создавать собственные карты.
- Возможность создавать модификации.
- Возможность загружать сторонние скрипты.
- Возможность подключать сторонние игровые пакеты.
- Возможность публиковать пользовательский контент.

Исключить:

- UGC.
- Workshop.
- Community maps.
- Public Mod API.
- Public Mod SDK.
- Сторонние плагины.
- Пользовательский marketplace.
- Инфраструктуру модерации пользовательского контента.
- Бессрочную совместимость внутренних API ради сторонних разработчиков.

Внутренние инструменты должны быть расширяемыми, но не обязаны предоставлять стабильный публичный API.

Конкретная лицензия исходного кода и коммерческая модель игры определяются отдельно.

---

# 4. Platform Policy

## 4.1. Windows x86-64

Единственная поддерживаемая платформа для:

- Game Client.
- KinetiK Studio.
- KinetiK Forge.
- KinetiK Sandbox.
- KinetiK Insight.
- Game Updater.
- Graphics Runtime.
- Внутренних инструментов разработки.

Для первого релиза графический клиент и редактор поставляются только под Windows. Границы рендерера, окна, ввода и аудио оставляют возможность последующего Linux-порта.

## 4.2. Linux x86-64

Предпочтительная production-платформа для:

- Dedicated Server.
- Game Backend.
- Matchmaking.
- Authentication.
- Server infrastructure.
- Database infrastructure.
- Server deployment.

## 4.3. Shared Runtime

Следующие модули должны поддерживать Windows и Linux:

- Core.
- Time.
- Memory.
- Jobs.
- Math.
- World.
- ECS.
- Physics.
- Destruction.
- Networking.
- Serialization.
- Asset loading.
- Package loading.
- Internal scripting.
- Shared gameplay simulation.

Dedicated Server рекомендуется также собирать под Windows для локальной разработки и тестирования.

## 4.4. Платформы вне первого релиза

Поставка первого релиза исключает:

- macOS.
- Android.
- iOS.
- Windows ARM64.
- Linux ARM64.
- Linux GUI Client.
- Linux Studio.
- Linux Renderer.

Не разрабатывать универсальный кроссплатформенный графический движок.

Платформенные зависимости размещать на границах общего Runtime и в адаптерах окон, ввода и аудио. Поддерживать один Vulkan-рендерер.

---

# 5. Экосистема проекта

| **Продукт** | **Назначение** |
| --- | --- |
| KinetiK Engine | Игровой движок |
| KinetiK Studio | Редактор карт и контента |
| KinetiK Forge | Asset Pipeline |
| KinetiK Sandbox | Технологические тесты |
| KinetiK Server | Серверный Runtime |
| KinetiK Insight | Диагностика и профилирование |
| KinetiK Hub | Управление проектами, при необходимости |

Не создавать отдельные приложения для каждого рабочего названия без необходимости.

Основное пространство имён:

```
namespace kinetik {}
```

Рабочие расширения:

- `.kinproj` — проект.
- `.kpak` — пакет ресурсов.
- `.kmap` — скомпилированная карта.
- `.kreplay` — повтор матча.

Название игры — **BTR: Build to Roll**.

KinetiK является рабочим брендом. Перед коммерческим использованием необходима проверка доступности названия.

---

# 6. Технологический стек

## 6.1. Основные технологии

| **Подсистема** | **Предпочтительная технология** |
| --- | --- |
| Язык | C++23 |
| Windows compiler | MSVC |
| Linux release toolchain | GCC + libstdc++, версии и базовый образ фиксируются в Phase 0 |
| Build configuration | CMake |
| Build system | Ninja |
| Windows SDK | Windows SDK |
| Graphics API | Vulkan (решение §6.2) |
| Presentation | SDL3 + Vulkan WSI для клиента и Sandbox, Qt Quick Scene Graph для Studio |
| Shaders | HLSL |
| Shader compiler | DXC с флагом `-spirv` |
| Compiled shaders | SPIR-V, валидация SPIRV-Tools |
| GPU memory | Vulkan Memory Allocator (VMA) |
| Editor UI | Qt 6 Quick / QML, Qt Quick Controls |
| Window / Input | SDL3 для Game Client и Sandbox, Qt Quick для Studio |
| Debug UI | Dear ImGui |
| ECS | EnTT |
| Physics | Jolt Physics |
| Mathematics | GLM |
| Match transport | Open-source GameNetworkingSockets, прямой UDP (§41) |
| Client API | HTTPS + JSON, libcurl в игровом клиенте |
| Audio | miniaudio |
| Internal scripting | Lua |
| Source assets | JSON |
| Configuration | TOML |
| Runtime metadata | FlatBuffers |
| Dedicated Server ↔ Backend | HTTPS + Protocol Buffers (§60) |
| Models | glTF 2.0 |
| Model importer | fastgltf или cgltf |
| Mesh optimization | meshoptimizer |
| Textures | KTX2 / Basis Universal |
| Compression | LZ4 / Zstandard |
| Content hashing | BLAKE3 |
| Local asset cache | SQLite |
| Backend database | PostgreSQL |
| Testing | GoogleTest |
| CPU profiling | Tracy |
| GPU profiling | Vulkan timestamp queries |
| Graphics debugging | RenderDoc |

Список содержит утверждённые решения с явной пометкой и кандидатов для последующей проверки.

Не подключать все библиотеки одновременно.

Перед подключением зависимости:

- Проверить официальную документацию.
- Проверить реальные API.
- Проверить поддержку целевых платформ.
- Проверить совместимость компиляторов.
- Проверить лицензирование.
- Проверить необходимость зависимости.
- Зафиксировать версию.
- При необходимости оформить ADR.

Shared Runtime использует подмножество C++23, проверяемое в CI на MSVC и GCC/libstdc++. В Phase 0 закрепить версии GCC, libstdc++ и базового Linux-образа сборки и запуска. Clang можно использовать в дополнительных проверках.

## 6.2. Graphics Backend Decision

**Vulkan — единственный графический backend KinetiK для Windows-клиента, Studio и Sandbox.** Linux dedicated server работает без графических зависимостей. Исходный язык шейдеров — HLSL. Forge компилирует их через DXC в SPIR-V по §27.

Vulkan 1.3 — исходный целевой профиль для прототипа. В Phase 1 проверить версию API устройства, нужные features и extensions, драйверы и поддержку вывода на эталонном Windows-ПК. Фактический минимум утвердить в ADR и использовать в рантайме, DXC и валидаторе шейдеров. Проверить один и тот же рендерер в отдельном окне и во viewport Qt Quick по §29.

На эталонной сцене снять CPU/GPU timings и p95/p99 времени кадра. Зафиксировать результаты вместе с моделью GPU и версией драйвера. Критерии нагрузочного прогона заданы в §67.

Справка: [SDL3 Vulkan surface](https://wiki.libsdl.org/SDL3/SDL_Vulkan_CreateSurface), [Интеграция Vulkan в Qt Quick](https://doc.qt.io/qt-6/qquickwindow.html), [DXC SPIR-V CodeGen](https://github.com/microsoft/DirectXShaderCompiler/blob/main/docs/SPIR-V.rst).

---

# 7. Архитектура репозитория

Использовать монорепозиторий.

Предварительная логическая структура:

```
Engine/
├── engine/
│   ├── core/
│   ├── platform/
│   │   ├── common/
│   │   ├── windows/
│   │   └── linux/
│   ├── memory/
│   ├── jobs/
│   ├── math/
│   ├── diagnostics/
│   ├── filesystem/
│   ├── serialization/
│   ├── assets/
│   ├── packages/
│   ├── world/
│   ├── rendering/
│   │   └── vulkan/
│   ├── physics/
│   ├── destruction/
│   ├── networking/
│   ├── animation/
│   ├── scripting/
│   ├── navigation/
│   ├── audio/
│   ├── input/
│   └── vfx/
│
├── studio/
│   ├── core/
│   ├── workspace/
│   ├── documents/
│   ├── commands/
│   ├── inspector/
│   ├── viewport/
│   ├── world-editor/
│   ├── asset-browser/
│   ├── prefab-editor/
│   └── tools/
│
├── tools/
│   ├── forge/
│   ├── importers/
│   ├── assetc/
│   ├── mapc/
│   ├── shaderc/
│   └── packc/
│
├── game/
│   ├── shared/
│   ├── client/
│   ├── server/
│   ├── gameplay/
│   ├── vehicles/
│   ├── weapons/
│   ├── attributes/
│   ├── abilities/
│   ├── cosmetics/
│   ├── modes/
│   └── ui/
│
├── backend/
│   ├── accounts/
│   ├── progression/
│   ├── economy/
│   ├── inventory/
│   ├── catalog/
│   ├── rewards/
│   └── matchmaking/
│
├── apps/
│   ├── client/
│   ├── server/
│   ├── studio/
│   └── sandbox/
│
├── schemas/
├── content/
├── shaders/
├── scripts/
├── tests/
├── benchmarks/
├── samples/
├── deployment/
├── docs/
├── cmake/
├── third_party/
├── CMakeLists.txt
├── CMakePresets.json
├── AGENTS.md
└── README.md
```

Это целевая логическая структура.

Не создавать пустые директории, фиктивные модули и неиспользуемые классы только ради соответствия плану.

---

# 8. Архитектурные границы

Разделить проект на следующие уровни.

## Shared Engine Runtime

Windows/Linux:

- Core.
- Memory.
- Jobs.
- World.
- ECS.
- Physics.
- Destruction.
- Networking.
- Serialization.
- Asset loading.
- Time.

## Graphics Runtime (поставка Windows)

- Vulkan.
- Vulkan WSI с SDL3 для клиента и Sandbox. Интеграция в Qt Quick Scene Graph для Studio.
- Renderer.
- Materials.
- Lighting.
- Animation presentation.
- VFX.
- Audio.
- Input.
- Graphics diagnostics.

## Studio \& Forge

Windows-only:

- Map Editor.
- Document model.
- Content editing.
- Asset processing.
- Import.
- Compilation.
- Package generation.
- Preview worlds.

## Game

- Vehicles.
- Weapons.
- Damage.
- Gameplay effects.
- Abilities.
- Cosmetics.
- Match rules.
- Game modes.
- HUD.

## Backend

- Accounts.
- Wallet.
- Ledger.
- Inventory.
- Catalog.
- Store.
- Rewards.
- Progression.
- Matchmaking.

Обязательные ограничения:

- Engine не зависит от Game.
- Game не зависит от Studio.
- Графические зависимости Vulkan принадлежат Graphics Runtime. SDL3 и Qt подключаются в соответствующих точках входа.
- Linux Dedicated Server не зависит от Qt.
- Backend не зависит от Renderer и Physics.
- Studio использует общий Engine Runtime.
- Не допускать циклических зависимостей.
- Игровая логика не использует нативные GPU-объекты.
- Внутренние ID ECS и Physics не используются как внешние контракты.

---

# 9. Build Architecture

Использовать отдельные CMake targets с контролируемыми зависимостями.

Предварительные targets:

```
kinetik-core
kinetik-memory
kinetik-jobs
kinetik-world
kinetik-serialization
kinetik-assets
kinetik-physics
kinetik-destruction
kinetik-networking
kinetik-scripting

kinetik-platform-windows
kinetik-platform-linux

kinetik-renderer-vulkan
kinetik-audio
kinetik-input
kinetik-vfx

kinetik-studio
kinetik-forge
kinetik-sandbox

kinetik-game-shared
kinetik-game-client
kinetik-game-server
kinetik-game-backend
```

Не создавать отдельный target для каждого небольшого класса или каталога.

Количество targets определяется реальными границами зависимостей.

Предварительные presets:

- `windows-dev`
- `windows-debug`
- `windows-client-release`
- `windows-studio-release`
- `windows-server-debug`
- `linux-server-release`
- `linux-server-sanitize`
- `linux-backend-release`

Поддержать:

- Debug.
- Release.
- RelWithDebInfo.

При headless-конфигурации CMake включает только серверные и общие цели. Проверку и поиск Qt, SDL3, Vulkan SDK, DXC и аудиозависимостей запускать только для целей, которым они нужны. Linux CI собирает и запускает сервер в окружении без графического стека и доступа к аудиоустройствам.

На начальном этапе предпочтительны статические библиотеки.

Не реализовывать универсальную систему динамических нативных плагинов.

---

# 10. Engine Core

Основные подсистемы:

- Application lifecycle.
- Logging.
- Assertions.
- Error handling.
- Diagnostics.
- Configuration.
- Time.
- Platform services.
- Filesystem.
- Virtual File System.
- Memory.
- Jobs.
- Type-safe identifiers.
- Event infrastructure.

Требования:

- RAII.
- Явное владение объектами.
- Корректная частичная инициализация.
- Корректное завершение.
- Предсказуемые ошибки.
- Минимум глобального состояния.
- Тестируемые API.
- Контролируемые зависимости.

Рассмотреть `std::expected` для ожидаемых ошибок.

Определить единую политику:

- Recoverable errors.
- Exceptions.
- Assertions.
- Fatal errors.

Не создавать собственные стандартные контейнеры и алгоритмы без практической необходимости.

---

# 11. Platform Architecture

Использовать стандартную библиотеку C++ там, где она решает задачу.

Не создавать универсальную оболочку каждого системного вызова.

Shared Runtime может использовать платформенные реализации для:

- Memory mapping.
- Filesystem-specific operations.
- Crash diagnostics.
- Dynamic library loading при необходимости.
- System information.
- Native asynchronous I/O при необходимости.

Windows-only модули могут использовать:

- Win32.
- Vulkan WSI для Windows.
- COM.
- Raw Input.
- GameInput.
- WASAPI.
- ETW.
- Windows Minidump.

Linux server-specific модули могут использовать:

- POSIX facilities.
- Linux process diagnostics.
- Linux memory mapping.
- Signals.
- Server deployment facilities.

Платформенно-зависимый код должен быть локализован в соответствующих модулях.

---

# 12. Memory Architecture

Разделить память по времени жизни:

| **Категория** | **Назначение** |
| --- | --- |
| Persistent | Время жизни приложения |
| World | Время жизни мира |
| Resource | Время жизни ресурсов |
| Frame | Временные данные кадра |
| Scratch | Временные вычисления |
| GPU | Графические ресурсы |

Использовать:

- RAII.
- Стандартные контейнеры.
- `std::pmr` при необходимости.
- Generational handles.
- Плотное хранение ECS.
- Arena allocators для временных данных.
- Pool allocators после профилирования.
- Deferred GPU destruction.

Data-Oriented Design использовать для массовых вычислений.

Не применять SoA ко всем структурам принудительно.

Не использовать `shared_ptr` повсеместно.

Предусмотреть диагностику:

- Peak RAM.
- VRAM.
- Allocation count.
- Resource lifetime.
- Memory budgets.
- Leaks.
- Fragmentation при необходимости.

---

# 13. Threading \& Job System

Предварительная модель:

- Main / Simulation Thread.
- Render execution.
- Network I/O.
- Audio processing.
- Shared Job System.
- I/O workers.

Первый прототип может выполнять часть подсистем последовательно.

Обязательные контракты:

- Явное владение изменяемыми данными.
- Определённые фазы исполнения.
- Command buffers.
- Immutable snapshots между подсистемами.
- Контролируемые точки синхронизации.
- Ограниченное число потоков.
- Учёт worker pools сторонних библиотек.

Постепенное развитие Job System:

1. Basic task execution.
2. Thread pool.
3. Task groups.
4. Task dependencies.
5. Parallel loops.
6. Cancellation.
7. Priorities.

Work stealing, fibers, lock-free structures и CPU affinity внедрять после измерений.

Не создавать отдельный постоянно работающий поток для каждой небольшой подсистемы.

---

# 14. Time \& Engine Loop

Разделить:

- Real Time.
- Simulation Time.
- Render Time.
- Network Time.
- Editor Time.
- Match Time.

Предварительные ориентиры:

- Simulation: 60 Hz.
- Network snapshots: 20–30 Hz.
- Rendering: независимо от симуляции.

Требования:

- Fixed timestep.
- Monotonic clock.
- Integer simulation ticks.
- Render interpolation.
- Pause.
- Single-step.
- Time scaling в инструментарии.
- Catch-up limits.
- Tick overrun diagnostics.

Не привязывать физику к FPS.

Не предполагать обязательную детерминированность физической симуляции между MSVC и GCC/Clang.

Не применять небезопасные floating-point оптимизации к симуляции без измерений и проверки сетевого поведения.

---

# 15. World \& ECS

Основной кандидат — EnTT.

Использовать композицию компонентов.

Поддерживать независимые экземпляры мира:

- Editor World.
- Simulation World.
- Server World.
- Preview World.
- Replay World.
- Test World.

Основные концепции:

- World.
- Entity.
- Component.
- System.
- Scene.
- Prefab.
- Transform hierarchy.
- Component registry.
- Entity command buffer.

Метаданные компонентов:

- Stable Component ID.
- Schema version.
- Serialization metadata.
- Editor metadata.
- Replication metadata.
- Client/server restrictions.
- Transient state.
- Component dependencies.

Не использовать динамическую рефлексию в каждом высокочастотном ECS update.

Предусмотреть:

- Entity creation.
- Deferred entity destruction.
- Component lifecycle.
- Generational handles.
- World initialization.
- World shutdown.
- World cloning.
- Reference remapping.
- Transform hierarchy updates.
- Cycle detection.
- Safe component modification.

Внешние ID не должны зависеть от внутреннего EnTT Entity ID.

---

# 16. Events \& Commands

Не создавать одну глобальную Event Bus для всех взаимодействий.

Разделить:

- Direct calls.
- Commands.
- Domain events.
- Frame events.
- Network messages.
- Editor commands.
- Jobs.

Для событий определить:

- Payload ownership.
- Lifetime.
- Delivery order.
- Execution thread.
- Subscription lifetime.
- Поведение при удалении сущностей.
- Допустимость повторной обработки.

Игровое состояние определяется авторитетной симуляцией.

Renderer, Audio и VFX реагируют на состояние и события, но не определяют игровой результат.

---

# 17. Coordinate \& Data Conventions

Предварительные соглашения:

| **Характеристика** | **Значение** |
| --- | --- |
| Handedness | Right-handed |
| Up axis | Y |
| Forward | -Z |
| Distance | Метры |
| Mass | Килограммы |
| Time | Секунды |
| Runtime angles | Радианы |
| Editor angles | Градусы |
| Rotation | Quaternion |
| Quaternion serialization | XYZW |
| Strings | UTF-8 |
| Binary endian | Little-endian |
| Lighting | Linear RGB |
| Color textures | sRGB |
| Data textures | Linear |
| Simulation time | Integer ticks |

### Unicode и UTF-8

UTF-8 обязателен для движка, игры, Studio, Forge, Sandbox, Dedicated Server и других инструментов проекта. Храни исходники и текстовые форматы проекта в UTF-8. Записывай текстовые данные, логи и перенаправленный вывод в UTF-8. В бинарных форматах и сетевых сообщениях кодируй текстовые поля в UTF-8 согласно контракту формата. Проверяй корректность UTF-8 при приёме внешних данных, когда формат требует UTF-8.

Командная строка, пути и отображаемый текст поддерживают Unicode, включая кириллицу. В Windows получай аргументы и открывай файлы через Unicode API. Преобразуй между UTF-8 и нативным UTF-16 на границе платформы или библиотеки. Результат не должен зависеть от CP1251, активной ANSI-кодовой страницы или системной локали. На границе пользовательского интерфейса используй Unicode-строки выбранного UI API.

При добавлении или изменении текстового формата и файлового сценария проверяй roundtrip текста и путь с кириллицей и пробелом на целевых платформах. Для внешних данных проверяй диагностируемый отказ на некорректной последовательности UTF-8.

Дополнительно утвердить:

- Matrix layout.
- Matrix multiplication order.
- Transform composition.
- Vulkan clip space. Зафиксировать ориентацию Y на границе проекции и viewport и проверить winding.
- Depth range.
- Reverse-Z.
- UV origin.
- Winding order.
- Front-face convention.
- Normal and tangent conventions.
- glTF import conversion.
- Physics conversion.
- Floating-point policy.
- World origin и допустимые диапазоны координат.

Не изменять соглашения неявно между подсистемами.

Сопровождать соглашения тестами.

---

# 18. Data Architecture

Разделить четыре независимых контракта:

1. Source Format.
2. Runtime Format.
3. Network Format.
4. Persistent Backend Data.

Конвейер:

```
Source Assets
      ↓
Import
      ↓
Validation / Migration
      ↓
Typed Asset Model
      ↓
Asset Compilation
      ↓
Runtime Resources
      ↓
Asset Manager
      ↓
Engine Runtime
```

Формат исходного документа не должен определять устройство Runtime-объекта.

## Матрица форматов

| **Данные** | **Source** | **Runtime** |
| --- | --- | --- |
| Configuration | TOML | C++ |
| Project | JSON | Typed model |
| Maps | JSON | FlatBuffers + Binary |
| Prefabs | JSON | FlatBuffers |
| Components | JSON | Typed binary |
| Materials | JSON | FlatBuffers |
| Models | glTF / GLB | Optimized Binary |
| Animation | glTF / GLB | Optimized Binary |
| Textures | PNG / TGA / EXR | KTX2 |
| Terrain | Heightmap / Binary | Chunked Binary |
| Collision | Mesh / JSON | Validated Binary |
| Destruction | JSON + Geometry | Binary |
| Particles / VFX | JSON | FlatBuffers |
| Shaders | HLSL | SPIR-V |
| Audio | WAV / FLAC | WAV / Opus |
| Fonts | TTF / OTF | Font resources |
| Localization | JSON | Binary |
| Scripts | Lua | Source / VM-specific cache |
| Vehicles | JSON | FlatBuffers |
| Weapons | JSON | FlatBuffers |
| Cosmetics | JSON | FlatBuffers |
| Game modes | JSON / Lua | Runtime definitions |
| Packages | — | KPAK |
| Replays | — | Chunked Binary |
| Game network | Версионированная спецификация сообщений | Binary поверх GameNetworkingSockets/UDP |
| Client API | Контракт HTTP API | JSON поверх HTTPS |
| Dedicated Server ↔ Backend | Схемы .proto | Protobuf поверх HTTPS |
| Asset cache | — | SQLite |
| Account data | — | PostgreSQL |
| CI/CD | YAML | — |

Правила:

- JSON — основной формат редактируемого контента.
- TOML — конфигурация.
- YAML — преимущественно инфраструктура.
- XML — только внешняя совместимость.
- FlatBuffers — неизменяемые структурированные метаданные.
- Специализированные бинарные массивы — геометрия и высокочастотные данные.
- Native C++ structures — изменяемое Runtime-состояние.

Не использовать JSON parsing внутри hot loops.

Не сериализовать C++-структуры через `sizeof(struct)`.

Не связывать форматы с ABI компилятора.

---

# 19. Identifiers \& Asset Registry

Предусмотреть отдельные типы:

- Asset UUID.
- Runtime Asset ID.
- Asset Handle.
- Persistent Entity UUID.
- Runtime Entity ID.
- Network Entity ID.
- Content Hash.
- Component ID.
- Fragment ID.

Asset UUID сохраняется при переименовании и перемещении файла.

Content Hash предназначен для проверки содержимого и кеширования.

Путь файла не является постоянным ID ресурса.

Runtime ID может изменяться между независимыми сборками.

Предусмотреть:

- Asset Registry.
- Dependency Graph.
- Reference resolution.
- Missing asset diagnostics.
- Duplicate UUID detection.
- Stale handle detection.

Клиент и сервер должны согласовывать сетевые идентификаторы и ревизию контента.

---

# 20. KinetiK Forge — Asset Pipeline

Forge является частью технологического фундамента.

Forge работает исключительно на Windows, но формирует ресурсы для Windows-клиента и Linux-сервера.

Возможности:

- Asset discovery.
- Import.
- Metadata generation.
- Validation.
- Schema migration.
- Dependency tracking.
- Incremental compilation.
- Mesh processing.
- Texture processing.
- Shader compilation.
- Collision preparation.
- Package generation.
- Target-specific outputs.

Предварительные CLI-команды:

```
assetc import
assetc validate
assetc compile
assetc inspect
assetc dependencies
assetc migrate
assetc pack
assetc unpack
```

Кеш сборки учитывает:

- Исходное содержимое.
- Зависимости.
- Версию импортера.
- Версию компилятора.
- Runtime schema version.
- Настройки импорта.
- Целевую платформу.

Редактор и CI используют одну реализацию Asset Pipeline.

Не создавать отдельные несовместимые компиляторы для редактора и production.

Не перекомпилировать весь контент при каждом локальном изменении.

---

# 21. Client / Server Content Separation

Forge формирует раздельные наборы ресурсов.

## Client Content

- Models.
- Materials.
- Textures.
- SPIR-V shaders.
- Animation presentation.
- Audio.
- VFX.
- Localization.
- Client UI.
- Необходимые данные физики и игровой симуляции.

## Server Content

- Collision geometry.
- Physics materials.
- Authoritative entity definitions.
- Destruction structures.
- Gameplay parameters.
- Spawn points.
- Objectives.
- Server scripts.
- Navigation data при необходимости.

Dedicated Server не загружает ненужные визуальные ресурсы.

Клиентские и серверные пакеты должны иметь согласованную gameplay content revision.

Не предполагать бинарную совместимость сериализованных внутренних структур Jolt между Windows и Linux.

Обязательный технический прототип:

- Подготовить collision resource в Forge на Windows.
- Загрузить его в Windows Runtime.
- Загрузить его в Linux Runtime.
- Сравнить корректность геометрии и физических запросов.

Переносимое описание коллизий использовать по умолчанию. Оптимизированные данные, зависящие от ABI, помечать версией Jolt, версией формата и профилем целевой сборки. Загрузчик отклоняет несовместимый профиль с диагностикой.

Пути в исходных ссылках и пакетах относительны и используют `/`. Forge сравнивает регистр каждого сегмента пути с фактическим именем, отклоняет Windows/Linux-коллизии вроде `Tank.glb` и `tank.glb` и проверяет ссылки до упаковки.

Windows CI публикует собранный Forge тестовый серверный пакет и манифест ревизии. Linux CI загружает этот артефакт тем же рантаймом, что использует Dedicated Server, проверяет ревизию и выполняет контрольные физические запросы. С Phase 5 проверять полный путь от исходной карты.

---

# 22. Asset Manager

Требования:

- Typed handles.
- Resource registry.
- Resource lifetime.
- Synchronous loading для инструментов при необходимости.
- Asynchronous loading.
- Dependency loading.
- Request deduplication.
- Error reporting.
- Placeholder resources.
- Hot reload.
- Memory budgets.
- Resource eviction.
- Streaming.
- Cancellation.

Предварительные состояния:

```
Unloaded
Queued
Loading
Ready
Failed
Evicting
```

Hot reload должен иметь определённый контракт замены ресурса.

GPU resources освобождаются только после окончания использования GPU.

Первый прототип может использовать простой загрузчик.

Сложный streaming вводить только при появлении соответствующих объёмов данных.

---

# 23. KPAK Package Format

Предварительная структура:

```
Header
Manifest
Asset Index
Chunk Table
Data Chunks
Integrity Metadata
Optional Signature
```

Требования:

- Little-endian.
- Explicit serialization.
- 64-bit offsets.
- Random access.
- Independent compressed chunks.
- Asynchronous reads.
- Bounds checking.
- Integrity verification.
- Versioning.
- Resource size limits.
- Integer overflow protection.
- Decompression bomb protection.

Методы сжатия:

- None.
- LZ4.
- Zstandard.

Не сжимать весь пакет одним непрерывным потоком.

Не сжимать повторно KTX2 и Opus без измеримой пользы.

Поддерживать клиентские и серверные варианты пакетов.

На ранней стадии допускается Directory VFS.

Полноценный KPAK утверждается после проверки:

- Roundtrip.
- Random access.
- Corrupted inputs.
- Fuzzing.
- Windows/Linux compatibility.
- Loading benchmarks.

---

# 24. Versioning \& Migration

Независимые версии:

- Engine Version.
- Project Schema.
- Map Schema.
- Asset Schema.
- Component Schema.
- Package Format.
- Network Protocol.
- Script API.
- Replay Format.
- Game Content Revision.
- Backend Schema.

Политика:

- Исходный контент мигрирует.
- Runtime-ресурсы пересобираются.
- Кеш может инвалидироваться.
- Внутренние API допускают контролируемый рефакторинг.
- Старые форматы не поддерживаются бесконечно.
- Аккаунты и приобретённые предметы требуют сохранения данных.
- Сетевые версии согласуются при подключении.

Для каждого формата определить:

- Version.
- Endianness.
- Допустимые размеры.
- Validation rules.
- Migration policy.
- Compatibility rules.

---

# 25. Rendering Architecture

KinetiK Renderer использует Vulkan по §6.2.

Логическая структура:

```
World
   ↓
Render Extraction
   ↓
Render World / Snapshot
   ↓
Visibility
   ↓
Render Passes / Render Graph
   ↓
KinetiK Renderer
   ↓
Vulkan
   ↓
SDL3 + swapchain движка / offscreen-цель для Qt Quick
```

Публичная граница рендерера описывает операции, нужные клиенту и Studio. Детали Vulkan остаются внутри графического модуля.

Game обращается к рендереру через высокоуровневый API. Клиент и Sandbox получают расширения Vulkan instance, поверхность и размер framebuffer через SDL3. В этом режиме движок управляет swapchain и уничтожает его до освобождения поверхности. В Studio рендерер рисует в offscreen-цель, которую Qt Quick композитит в интерфейс. Qt Quick управляет окном, swapchain и выводом кадра Studio. Общие проходы сцены отделены от вывода кадра. Нативные дескрипторы окон остаются в адаптерах.

## Foundation Rendering

- Device initialization.
- Adapter selection.
- Feature validation.
- Command queues.
- Command pools.
- Command buffers.
- Swapchain.
- Fences и semaphores.
- Descriptor pools, sets и layouts.
- GPU resource creation.
- Resource uploads.
- Pipeline barriers и image layout transitions.
- Mesh rendering.
- Camera.
- Depth testing.
- Basic textures.
- Basic materials.
- Directional lighting.
- Debug drawing.
- Resize handling.

## Production Rendering

- PBR.
- HDR.
- Tone mapping.
- Dynamic shadows.
- Instancing.
- Frustum culling.
- LOD.
- Transparency.
- Decals.
- Particles.
- Material system.
- Shader reflection.
- Pipeline cache.
- Render Graph.

## Advanced Rendering

После профилирования:

- Forward+.
- SSAO.
- Volumetric effects.
- Texture streaming.
- GPU particles.
- GPU-driven rendering.
- Occlusion culling.
- Bindless resources.
- Async compute.

Ray tracing не является обязательным.

---

# 26. GPU Resource Management

Предусмотреть:

- Buffer resources.
- Texture resources.
- Render targets.
- Depth targets.
- Descriptor sets и pipeline layouts.
- Graphics и compute pipelines.
- Shader resources.
- Upload memory.
- Readback memory.
- Deferred destruction.
- Frames in flight.
- Fence-based lifetime.
- Resource state tracking.
- VRAM budgets.

Использовать Vulkan Memory Allocator после проверки совместимости с выбранным профилем. Учитывать время жизни ресурсов и синхронизацию в рендерере.

Не создавать и уничтожать GPU-ресурсы без контроля времени их фактического использования.

Обязательная проверка:

- Resize.
- Minimize/restore.
- Window destruction.
- Repeated scene loading.
- Resource replacement.
- Hot reload.
- Диагностика `VK_ERROR_DEVICE_LOST`.
- Application shutdown.

---

# 27. Shader \& Material System

Исходный язык — HLSL. Forge компилирует каждый entry point в SPIR-V через DXC с явными stage profile и Vulkan target environment. Начальный профиль соответствует кандидату Vulkan 1.3 из §6.2.

```powershell
dxc -spirv -fspv-target-env=vulkan1.3 -T vs_6_0 -E VSMain -Fo shader.vert.spv shader.hlsl
spirv-val --target-env vulkan1.3 shader.vert.spv
```

- Фиксировать версии DXC и SPIRV-Tools. Для release-сборок Forge компилирует и валидирует шейдеры заранее. Клиент загружает готовые модули SPIR-V и метаданные.
- Явно назначать descriptor set и binding через `[[vk::binding(binding, set)]]`. Сверять SPIR-V reflection с descriptor set layouts и pipeline layout. Проверять offsets и размеры полей буферов относительно C++.
- Ключ кэша шейдера включает исходник и include-файлы, entry point, stage profile, defines, параметры компиляции и версию DXC.

Предусмотреть:

- Shader stages.
- Shader variants.
- Compile diagnostics.
- Shader reflection.
- Resource binding metadata.
- Pipeline descriptions.
- Material parameters.
- Texture slots.
- Material instances.
- Material overrides.
- Pipeline cache.
- Development hot reload.

Не допускать неконтролируемого роста shader permutations.

Не компилировать большое количество production shaders во время активного матча без необходимости.

Материалы не должны определять физические свойства объекта напрямую.

Visual Material и Physics Material являются независимыми ресурсами.

---

# 28. Graphics Quality

Визуальное направление первой игры:

- Semi-cartoon stylized realism. Узнаваемые материалы и механика сочетаются с укрупнёнными деталями, мягкими кромками и выразительными пропорциями.
- Для техники BTR характерны окрашенный металл, резина и ткань. Форму и уровень модуля должно быть видно без подсветки.
- Выразительные силуэты.
- Читаемость техники.
- Современные эффекты.
- Модульное окружение.
- Хорошая производительность.

Quality profiles:

- Low.
- Medium.
- High.
- Ultra.

Настраиваемые параметры:

- Render scale.
- Texture quality.
- Shadow quality.
- Shadow distance.
- LOD.
- Particle count.
- Cosmetic debris.
- Volumetric effects.
- Post-processing.

Графические настройки не должны удалять значимые игровые препятствия и предоставлять существенное преимущество.

Не ориентировать минимальные требования на RTX 3090 Ti.

Определить слабую, среднюю и мощную тестовые конфигурации.

---

# 29. KinetiK Studio — основная концепция

Studio — полноценный внутренний редактор карт и контента.

Платформа — Windows x64.

UI — Qt 6 Quick / QML. Qt Quick Controls используются как основа для собственных компонентов и стилей Studio.

Viewport использует общий KinetiK Renderer.

Studio разрабатывается одновременно с Engine.

Не откладывать редактор до завершения игровой логики.

Архитектура:

```
Studio Application
├── Workspace
├── Document Model
├── Selection Model
├── Command History
├── Component Inspector
├── Asset Browser
├── Tool Registry
├── Editor Viewport
├── Preview Worlds
└── Engine Runtime
```

Обязательный ранний технический прототип:

- QML-оболочка на Qt Quick с Vulkan backend и viewport на собственном `QQuickItem`.
- Общий KinetiK Renderer рисует сцену во внеэкранное Vulkan-изображение. Первая схема для проверки — единое Vulkan-устройство с Qt Quick, композиция изображения через scene graph, вывод через swapchain Qt Quick. Проверить совместимость функций устройства, порядок команд, переходы layout, синхронизацию и время жизни изображения. Проверить отсутствие копирования через CPU.
- Проверить QML-оверлей поверх живой сцены, мышь и клавиатуру в viewport, переключение фокуса, resize, DPI и повторное создание окна. Те же проверки жизненного цикла выполнить в SDL3 Sandbox.
- Зафиксировать схему интеграции и владельцев Vulkan-ресурсов в ADR Phase 1.
- Resize.
- DPI scaling.
- Focus handling.
- Input.
- Repeated viewport creation/destruction.
- Correct GPU resource lifetime.

Не создавать второй независимый рендерер специально для Studio.

---

# 30. Studio UI Architecture

QML отвечает за компоновку, стили, панели и взаимодействие. Документ карты, выделение, команды редактирования, undo/redo и симуляция остаются в C++. QML получает данные через модели и узкие C++-интерфейсы. Viewport передаёт снимок сцены в поток рендеринга. Изменения редактируемого мира проходят через команды документа.

Основные элементы:

- Menu bar.
- Toolbars.
- Dockable panels.
- Central viewport.
- World hierarchy.
- Inspector.
- Asset browser.
- Console.
- Diagnostics.
- Status bar.
- Document tabs.

Требования:

- Persistent layout.
- Keyboard shortcuts.
- Multi-selection.
- Context actions.
- Search.
- Drag and drop.
- Property editing.
- Selection synchronization.
- Undo/Redo.
- Autosave.
- Recovery.
- Atomic save.

Общая инфраструктура должна переиспользоваться всеми инструментами.

Не создавать каждую панель как отдельное несвязанное приложение.

Dear ImGui использовать преимущественно для runtime debugging.

---

# 31. Map Editor MVP

Обязательные возможности:

- Создание проекта.
- Создание карты.
- Открытие карты.
- Сохранение карты.
- 3D viewport.
- Editor camera.
- World hierarchy.
- Создание сущностей.
- Удаление сущностей.
- Дублирование объектов.
- Multi-selection.
- Translate.
- Rotate.
- Scale.
- Transform gizmos.
- Grid snapping.
- Local/world transforms.
- Component Inspector.
- Asset Browser.
- Импорт моделей.
- Назначение материалов.
- Collision authoring.
- Debug visualization.
- Prefab creation.
- Prefab placement.
- Undo/Redo.
- Map validation.
- Map compilation.
- Play in Editor.

Критерий готовности:

Разработчик создаёт небольшую трёхмерную карту без изменения C++-кода.

---

# 32. Advanced Map Editor

Последующие возможности:

- Layers.
- Visibility groups.
- Entity locking.
- Prefab overrides.
- Geometry tools.
- Terrain editing.
- Lighting tools.
- Environment settings.
- Sky.
- Fog.
- Water.
- Decals.
- Physics materials.
- Destruction authoring.
- Collision editing.
- Navigation editing.
- Spawn points.
- Trigger volumes.
- Objectives.
- Audio emitters.
- VFX placement.
- Performance visualization.

Общие компоненты редактора относятся к Studio.

Специфичные игровые инструменты подключаются со стороны Game.

Не помещать логику Siege, Tank, Credits и Rank внутрь базового Map Editor.

---

# 33. Document Model \& Undo/Redo

Все изменения редактируемых документов должны проходить через контролируемые команды.

Предусмотреть:

- Create Entity.
- Delete Entity.
- Duplicate Entity.
- Set Property.
- Add Component.
- Remove Component.
- Transform Entity.
- Reparent Entity.
- Instantiate Prefab.
- Apply Override.

Требования:

- Undo.
- Redo.
- Transactions.
- Command merging.
- Multi-object editing.
- Reference preservation.
- Dirty document tracking.
- Autosave.
- Recovery.
- Atomic save.

Перемещение объекта мышью должно создавать одну логическую операцию.

Не сериализовать весь мир после каждого изменения свойства без практического обоснования.

Документ и Runtime World не являются одним и тем же контрактом.

---

# 34. Prefab Architecture

Prefab — переиспользуемое описание сущности или группы сущностей.

Предусмотреть:

- Stable Prefab UUID.
- Entity hierarchy.
- Component definitions.
- Instance overrides.
- Stable property paths.
- Reference remapping.
- Dependency validation.
- Preview.

Определить правила:

- Обновления исходного prefab.
- Сохранения локальных overrides.
- Добавления и удаления компонентов.
- Разрешения конфликтов.
- Запрета циклических зависимостей.
- Вложенных prefab при необходимости.

Не реализовывать сложную систему наследования prefab до появления соответствующих задач.

---

# 35. Map Source Format

Предварительный формат:

```
industrial.map/
├── map.json
├── environment.json
├── lighting.json
├── layers/
├── entities/
├── terrain/
└── scripts/
```

Требования:

- Stable UUID.
- Schema version.
- Entity references.
- Layers.
- Prefab instances.
- Overrides.
- Asset dependencies.
- Validation.
- Source control friendly serialization.
- Возможность частичной компиляции.

Не хранить крупную карту одним огромным JSON без обоснования.

Не создавать отдельный файл для каждой мелкой сущности, если это ухудшает работу редактора и файловой системы.

Гранулярность хранения определить по результатам прототипирования.

---

# 36. Map Compiler

Map Compiler обеспечивает:

- Validation.
- Reference resolution.
- Prefab expansion.
- Dependency collection.
- Transform processing.
- Collision preparation.
- Static geometry processing.
- Spatial metadata.
- Runtime entity generation.
- Client/server content separation.
- Package generation.

Конвейер:

```
Source Map
     ↓
Map Compiler
     ├── Windows Client Content
     └── Linux Server Content
```

Критерий:

Карта, созданная в Studio, компилируется Forge и загружается Runtime без использования редакторского формата документов.

Обе стороны используют согласованную ревизию карты.

---

# 37. Play in Editor

Studio запускает отдельный Simulation World.

Исходный Editor World не должен изменяться игровой симуляцией.

Поддержать:

- Play.
- Pause.
- Stop.
- Restart.
- Single-step.
- Runtime inspection.
- Debug draw.

Жизненный цикл:

1. Подготовить сцену.
2. Создать Simulation World.
3. Инициализировать системы.
4. Запустить симуляцию.
5. Завершить симуляцию.
6. Освободить ресурсы.
7. Вернуться к исходному Editor World.

Применять runtime-изменения к исходному документу только явно.

В перспективе поддержать запуск локального Windows Dedicated Server и нескольких клиентов.

---

# 38. Physics Architecture

Предпочтительный backend — Jolt Physics.

Общие технологии:

- Static bodies.
- Dynamic bodies.
- Kinematic bodies.
- Collision shapes.
- Constraints.
- Raycast.
- Shape cast.
- Contact events.
- Collision filtering.
- Physics materials.
- Sleeping.
- Continuous collision detection.

Определить:

- Body ownership.
- Entity-to-body mapping.
- Shape caching.
- Physics lifecycle.
- Transform synchronization.
- Threading contracts.
- Contact event delivery.
- Collision layers.
- Query filtering.

Не использовать физические ID как внешние стабильные идентификаторы.

Не допускать циклической перезаписи Transform между ECS и Physics.

Физическая симуляция работает с fixed timestep.

Physics Debug Draw доступен в Sandbox и Studio.

---

# 39. Spatial Architecture

Предусмотреть пространственные запросы для:

- Rendering.
- Physics.
- Gameplay.
- Destruction.
- Navigation.
- Network relevance.

Использовать подходящие структуры:

- BVH.
- Spatial grid.
- Physics broadphase.
- Visibility cells.
- Navigation graph.
- World chunks.

Не создавать единственную универсальную пространственную структуру для всех подсистем.

Типовые арены могут полностью загружаться в память.

Open-world streaming не является обязательным требованием.

---

# 40. Destruction Architecture

Разрушаемость является технологической возможностью Engine.

Игровые последствия определяются Game.

Уровни:

1. Cosmetic destruction.
2. Segment destruction.
3. Structural destruction.
4. Terrain deformation.

MVP:

- Cosmetic destruction.
- Segment destruction.

Модель:

- Pre-fractured assets.
- Stable fragment IDs.
- Damageable segments.
- Collision state changes.
- Visual state changes.
- Cosmetic debris.
- Authoritative fragments.

Поддержать:

- Изменение состояния геометрии.
- Изменение коллизий.
- События разрушений.
- Сохранение состояния.
- Восстановление карты.
- Сетевую синхронизацию.
- Late join.
- Replay.
- Обновление проходимости.

Сервер синхронизирует значимое игровое состояние.

Мелкие декоративные обломки могут симулироваться локально.

Ограничивать:

- Active bodies.
- Fragment lifetime.
- Physics cost.
- Debris count.
- Network updates.

Не внедрять полноценную воксельную архитектуру и произвольное CSG-разрушение в MVP.

Studio должен позволять настраивать и тестировать разрушаемые конструкции.

---

# 41. Networking Architecture

Production-конфигурация:

```
Windows Game Client
         ↕
Linux Dedicated Server
```

Модель:

**Authoritative Dedicated Server.**

Клиент отправляет input-команды.

Сервер определяет:

- Положение сущностей.
- Физическое состояние.
- Выстрелы.
- Попадания.
- Урон.
- Разрушения.
- Игровые цели.
- Результат матча.

Разделить:

- Transport.
- Connection lifecycle.
- Message encoding.
- Replication.
- Gameplay synchronization.
- Session management.

**Транспорт матча для MVP — open-source GameNetworkingSockets поверх прямого UDP.** Выделенный сервер слушает назначенный endpoint. Клиент открывает одно соединение. Steam Datagram Relay рассматривается отдельным решением при интеграции Steamworks.

| Поток | Правила доставки |
| --- | --- |
| Ввод клиента | Ненадёжные сообщения. Передавать номер команды и ограниченное число недавних команд. Сервер отбрасывает дубликаты и команды вне допустимого окна. Одноразовые действия применяются один раз. |
| Снимки сервера | Ненадёжные сообщения с номером снимка, серверным тиком и последним обработанным номером ввода. Клиент отбрасывает устаревшие снимки, интерполирует удалённые объекты и согласует предсказанное состояние локальной техники. |
| Вход и критические события | Надёжная доставка. Начальное состояние содержит ревизию мира, тик и текущее состояние значимых разрушений. Ограничивать размер и объём передач, чтобы начальная загрузка не задерживала критические сообщения. |

Начать с простых снимков. Решение о baseline/delta compression и interest management принимать после измерений §67. Lag compensation включать по требованиям игрового режима после проверки базового предсказания.

Матчмейкер по HTTPS возвращает endpoint и короткоживущий билет, связанный с игроком и матчем. Клиент проверяет идентичность сервера до передачи билета. Сервер проверяет билет, срок действия, право на место и применимость версии протокола и ревизии карты до допуска к симуляции. Схему доверия проверить для standalone GameNetworkingSockets и зафиксировать в ADR до внешнего теста с аккаунтами. При повторном входе сервер заново подтверждает право на место и выдаёт актуальное состояние, включая разрушения.

Справка — [GameNetworkingSockets](https://github.com/ValveSoftware/GameNetworkingSockets).

Не передавать нативные ECS и Physics структуры по сети.

Не использовать JSON для высокочастотных сетевых пакетов.

Не фиксировать битовые размеры полей до тестирования допустимых диапазонов и погрешностей.

Не предполагать идентичность симуляции на Windows и Linux.

---

# 42. Networking Validation

Обязательные сценарии:

- Windows client ↔ Linux server по прямому UDP, включая подключение вне LAN и проверку разных портов параллельных экземпляров.
- Windows client ↔ Windows local server.
- Билет истёк, относится к другому матчу или предъявлен повторно. Клиент отклоняет неподтверждённую идентичность сервера.
- Latency.
- Jitter.
- Packet loss.
- Packet duplication.
- Packet reordering.
- Disconnect.
- Reconnect.
- Late join.
- Server overload.
- Protocol mismatch.
- Content mismatch.
- Malformed packets.
- Destroyed map state synchronization.

В Phase 1 два Windows-клиента подключаются к Linux headless-серверу. Один клиент управляет упрощённой гусеничной машиной, второй наблюдает. Машина проходит трассу, останавливается перед барьером, а после смены состояния барьера на сервере проезжает через освободившийся проход. Второй клиент затем запускает новую сессию и получает актуальное состояние карты при подключении.

- Профили прогона: без искусственных помех и 100 мс RTT с 1% случайной потери пакетов в каждом направлении. Сохранять конфигурацию и seed прогона.
- Собирать число и p95 величины коррекций локальной машины, отдельно отмечать коррекции при столкновениях. Начальный ориентир на участке без контактов — p95 не более 0,5 м, чтобы выявить крупные скачки ещё на прототипе.
- Проверять, что оба клиента получают новое состояние коллизии в пределах 500 мс после изменения на сервере, а поздно подключившийся клиент применяет его до начала управления.
- В Phase 1 провести технический прогон прямого UDP с нумерованным вводом, снимками и надёжной загрузкой состояния при входе. Использовать тестовые сессии. Production-вход через Backend проверить до внешнего теста с аккаунтами.
- Записать результаты сериализации и проверить состав зависимостей Linux-сервера. При расхождении описать причину, ограничение и решение до утверждения контрактов репликации.

Не откладывать проверку всех сетевых рисков до готовности рендерера и редактора.

---

# 43. Internal Scripting

Lua является потенциальным внутренним инструментом.

Назначение:

- Map events.
- Triggers.
- Objectives.
- Match rules.
- Tutorials.
- Special abilities.
- Internal automation.

Не использовать Lua для:

- Основной физики.
- Рендеринга.
- Массового ECS update.
- Высокочастотной репликации.

Не предоставлять публичный Script SDK.

Не принимать пользовательские скрипты.

Предусмотреть:

- Controlled bindings.
- Memory limits.
- Execution limits.
- Error handling.
- Client/server script separation.
- Argument validation.

Не распространять непроверенный внешний bytecode.

Не внедрять Lua до появления практической задачи, которую неудобно решать декларативными данными и C++.

---

# 44. Input, Audio, Animation \& VFX

## Input

SDL3 поставляет события клавиатуры, мыши и геймпада игровому клиенту и Sandbox. Qt обрабатывает события и фокус в Studio. Оконные адаптеры преобразуют их в единое представление ввода.

Действия, бинды, контексты, чувствительность и переназначение описываются переносимыми типами. Слой ввода формирует команды симуляции. Shared gameplay принимает эти команды независимо от API устройств и настроек окна.

## Audio

Вывод звука и доступ к устройствам проходят через адаптер miniaudio. Аудиособытия и их параметры остаются переносимыми. Dedicated Server обходится без аудиобэкенда и устройств вывода.

- Audio resources.
- Spatial audio.
- Listener.
- Audio events.
- Volume groups.
- Voice limits.
- Sound variations.
- Music streaming.

## Animation

- Transform animation.
- Animation clips.
- Playback.
- Event markers.
- Blending.
- Procedural animation.
- Skeletal animation при необходимости.

## VFX

- Particle emitters.
- Spawn rate.
- Particle lifetime.
- Curves.
- Materials.
- Trails.
- Decals.
- Effect events.
- Quality budgets.

Расширенные редакторы реализуются после соответствующих Runtime-систем.

---

# 45. KinetiK Sandbox

Обязательное Windows-приложение для разработки и диагностики технологий.

Пример сценариев:

```
core-basic
world-basic
ecs-stress
rendering-basic
shader-validation
material-preview
mesh-import
texture-loading
physics-basic
physics-stress
destruction-segments
asset-loading
asset-streaming
network-replication
network-prediction
vehicle-tracked
vehicle-wheeled
particles-stress
memory-stress
```

Headless тесты Shared Runtime также должны работать на Linux без GUI Sandbox.

Sandbox не должен зависеть от полной игры.

Не использовать Game Client как единственный инструмент проверки Engine.

---

# 46. Game Layer — общие требования

Первая игра является потребителем Engine.

Игровой слой определяет:

- Технику.
- Вооружение.
- Урон.
- Способности.
- Игровые бонусы.
- Командные роли.
- Игровые режимы.
- Косметику.
- HUD.
- Match rules.

Engine предоставляет механизмы.

Game определяет правила их применения.

Не переносить игровые сущности и продуктовые механики в Engine Core.

---

# 47. Vehicle Architecture

Использовать термин Vehicle, а не Tank, в общих системах техники.

Основные модели перемещения:

- Tracked.
- Wheeled.

Перспективные:

- Hover.
- Walker.

Hover и Walker не реализуются в первом MVP.

Колёсные конфигурации:

- 4×4.
- 6×6.
- 8×8.

Количество осей, колёс и их параметры задаются данными.

Модульные части:

- Hull.
- Chassis.
- Locomotion.
- Suspension.
- Powertrain.
- Armor.
- Turret.
- Weapon.
- Equipment.
- Sensors.
- Energy.
- Abilities.

Использовать композицию компонентов.

Не создавать глубокую иерархию классов техники.

Игроки, боты и сеть используют общий контракт управления.

Внутренняя модульность не означает возможность замены пользователем всех деталей.

---

# 48. Vehicle Physics

В Phase 1 сделать полигон из примитивов с ровной площадкой, склоном и препятствием. Проверить на одной упрощённой гусеничной и одной колёсной машине отклик на ввод, разворот на месте для гусеничной, поворот и торможение для колёсной, подъём и спуск, реакцию на контакт и поведение камеры. Зафиксировать параметры успешного прогона и места, где нужна аркадная стабилизация. В сетевой сценарий §42 входит гусеничная машина. В Phase 9 обе модели проходят сетевую проверку.

Гусеничная техника:

- Rigid body.
- Suspension contacts.
- Differential traction.
- Разворот на месте.
- Контроль сцепления.
- Аркадная стабилизация.
- Визуальная анимация гусениц.

Не симулировать каждое звено гусеницы отдельным физическим телом.

Колёсная техника:

- Configurable axles.
- Steering.
- Driven wheels.
- Braking.
- Suspension.
- Tire friction.
- Rolling resistance.
- Power distribution.
- Center of mass.
- Speed limits.

Рассмотреть готовые vehicle controllers Jolt перед созданием собственных.

Физические материалы:

- Asphalt.
- Concrete.
- Sand.
- Mud.
- Snow.
- Ice.
- Rubble.
- Water.

Поверхности могут влиять на:

- Traction.
- Friction.
- Rolling resistance.
- VFX.
- Audio.
- Wheel/track marks.

Различия между шасси должны ощущаться в игровом процессе.

Конкретные характеристики определяются балансом.

---

# 49. Combat \& Gameplay Effects

Общие системы:

- Health.
- Armor.
- Damage.
- Resistance.
- Attributes.
- Abilities.
- Status Effects.
- Cooldowns.
- Equipment.

Виды поведения оружия:

- Hitscan.
- Projectile.
- Continuous beam.
- Area effect.
- Reload.
- Recoil.
- Spread.
- Heat.
- Energy.

Gameplay Effect System:

- Add.
- Multiply.
- Override.
- Duration.
- Priority.
- Stacking.
- Source identity.
- Expiration.
- Removal policy.

Применение:

- Ускорение.
- Замедление.
- Щит.
- Ремонт.
- Повреждение двигателя.
- Повреждение движителей.
- Влияние поверхности.
- Усиление или ослабление характеристик.
- Эффекты режима.

Все значимые боевые эффекты авторитетно рассчитываются сервером.

---

# 50. Game Modes

Переиспользуемые игровые системы:

- Teams.
- Spawn.
- Objectives.
- Score.
- Match timer.
- Match phases.
- Respawn policy.
- Victory conditions.
- Loadout restrictions.
- Triggers.
- Match modifiers.

Перспективные режимы:

- Deathmatch.
- Team Deathmatch.
- Capture the Flag.
- Domination.
- Siege.
- Convoy.
- Frontline.
- Reactor.
- Extraction.

Первый игровой vertical slice и MVP используют один режим — Team Deathmatch. Команды получают очки за уничтожение техники противника. Матч завершается при достижении лимита очков или времени. Ничья при равном счёте допустима. Продолжительность, лимит и задержка возрождения хранятся в конфигурации режима и уточняются плейтестом.

Siege — следующий режим после первого закрытого теста. Он проверяет динамическое окружение и асимметричные задачи.

Не реализовывать все режимы одновременно.

---

# 51. Gameplay Roles

Роль определяется техникой, вооружением и оборудованием.

Потенциальные роли:

- Scout.
- Assault.
- Defender.
- Engineer.
- Support.
- Sniper.
- Siege.
- Interceptor.
- Artillery.

Команды могут иметь разные цели и доступные механики.

Не делать поддержку полностью беспомощной без команды.

При начислении наград учитывать вклад разведки, поддержки, ремонта и выполнения целей.

---

# 52. Cosmetics \& Skins

Система скинов относится к Game.

Engine предоставляет общие механизмы:

- Material overrides.
- Mesh overrides.
- Visual attachments.
- VFX references.
- Audio references.

Поддерживаемая косметика:

- Hull skins.
- Chassis skins.
- Turret skins.
- Weapon skins.
- Camouflage.
- Paint.
- Decals.
- Fire VFX.
- Impact VFX.
- Movement effects.
- Destruction effects.
- Cosmetic audio.
- Profile cosmetics.

Разделить:

- Gameplay Definition.
- Visual Definition.
- Cosmetic Definition.
- Item Definition.
- Store Offer.

Скины не изменяют:

- Авторитетные коллизии.
- Урон.
- Скорость.
- Здоровье.
- Дальность обнаружения.
- Боевые параметры.

Учитывать читаемость техники и совместимость с базовой геометрией.

Цена не хранится внутри визуального ресурса.

Владение косметикой хранится в Backend.

---

# 53. Bonuses

Разделить три категории.

## Gameplay Bonuses

- Ускорение.
- Ремонт.
- Щиты.
- Восстановление энергии.
- Временные боевые эффекты.
- Обнаружение.

Управляются Match Server.

## Economic Boosters

- Дополнительный XP.
- Дополнительные Credits.
- Увеличение наград.
- Временные экономические эффекты.

Управляются Backend.

## Event Rewards

- Сезонные награды.
- Ограниченные предметы.
- Событийные валюты.

Не смешивать экономические эффекты с физической симуляцией.

Не продавать прямые боевые преимущества за премиальную валюту без отдельного продуктового решения.

---

# 54. Economy Architecture

Экономика не является частью Engine.

Предусмотреть 2–3 игровые валюты через расширяемый реестр.

Рабочая модель:

- Credits — основная игровая валюта.
- Cores — потенциальная премиальная валюта.
- Tokens — событийная валюта.

В MVP активны только Credits. Cores подключаются после определения сценария покупок, Tokens — после определения сценария событий. Названия предварительные.

Количество валют не фиксируется в структурах аккаунта или отдельных SQL-колонках.

XP и Skill Rating не являются валютами.

Использовать целочисленные значения.

Backend:

- Wallet.
- Ledger.
- Inventory.
- Catalog.
- Store.
- Rewards.
- Progression.
- Entitlements.
- Purchase.
- Events.
- Administration.

Первоначально Backend представляет собой модульный монолит.

Не создавать отдельный микросервис для каждой подсистемы.

---

# 55. Wallet, Ledger \& Inventory

Балансы и владение предметами являются авторитетными серверными данными.

Все экономические операции должны журналироваться.

Transaction metadata:

- Transaction ID.
- Account ID.
- Currency ID.
- Amount.
- Reason.
- Source ID.
- Timestamp.
- Idempotency key.
- Correlation ID.

Покупка выполняется атомарно:

1. Проверка требований.
2. Проверка баланса.
3. Списание валюты.
4. Выдача предмета.
5. Запись операции.

Повторная обработка запроса не должна повторно начислять награды или списывать валюту.

Inventory:

- Permanent.
- Consumable.
- Time-limited.
- Unlock.
- Entitlement.
- Stackable.
- Unique.

Не разрешать клиенту самостоятельно изменять баланс, XP и владение предметами.

---

# 56. Catalog \& Store

Item Definition отделяется от Store Offer.

Item Definition:

- Stable Item ID.
- Item type.
- Content reference.
- Compatibility.
- Localization.
- Rarity.
- Ownership policy.

Store Offer:

- Offer ID.
- Item references.
- Currency.
- Price.
- Availability period.
- Requirements.
- Purchase limits.
- Bundle composition.

Один предмет может продаваться отдельно, входить в набор и выдаваться как награда.

Изменение цен не требует пересборки графического контента.

Модель реальных платежей определяется отдельно.

Не внедрять платёжную инфраструктуру на стадии Engine Foundation.

---

# 57. Rank Progression

Игра поддерживает постоянные звания аккаунта, определяющие доступ к игровому контенту.

Разделить:

- Account Rank.
- Skill Rating.
- Vehicle Mastery.

Account Rank:

- Основан на накопленном XP.
- Открывает контент.
- Не уменьшается автоматически.

Skill Rating:

- Отражает уровень игрового мастерства.
- Может увеличиваться и уменьшаться.
- Используется matchmaking.

Vehicle Mastery:

- Отражает опыт владения конкретной техникой.
- Может предоставлять дополнительные награды.

Предварительный ориентир — около 30 званий.

Количество, названия и XP-пороги задаются данными.

Каждое звание:

- Stable Rank ID.
- Progression order.
- Required cumulative XP.
- Localization.
- Icon.
- Promotion reward.
- Progression revision.

В перспективе — Prestige Progression.

---

# 58. Requirement System

Звания могут определять доступ к:

- Технике.
- Шасси.
- Вооружению.
- Оборудованию.
- Способностям.
- Косметике.
- Игровым режимам.
- Рейтинговым матчам.
- Заданиям.
- Событиям.

Использовать общую Requirement System.

Условия:

- MinimumRank.
- OwnsItem.
- TrainingCompleted.
- AchievementCompleted.
- MinimumMastery.
- HasEntitlement.
- EventActive.
- AllOf.
- AnyOf.

Система возвращает результат и структурированные причины отказа.

Разделить:

- Locked.
- Available for acquisition.
- Owned.
- Equipped.

Получение звания не означает автоматическое приобретение открытых предметов.

Предпочтительная модель: предмет становится доступным после достижения звания и приобретается за игровую валюту либо получается как награда.

Не распространять произвольные проверки рангов по игровому коду.

---

# 59. XP \& Rewards

Источники XP:

- Combat.
- Assists.
- Damage.
- Support.
- Repair.
- Recon.
- Objectives.
- Defense.
- Escort.
- Significant destruction.
- Victory.
- Participation.

Предусмотреть:

- Anti-farming limits.
- Idempotent match processing.
- Reward history.
- Atomic promotion.
- Multiple promotions.
- Duplicate reward prevention.
- Progression revisions.

XP хранить в 64-битном целочисленном типе.

При изменении баланса:

- Не понижать автоматически достигнутое звание.
- Не отзывать приобретённые предметы без явной политики миграции.
- Не выдавать повторно полученные награды.

Matchmaking учитывает:

- Skill Rating.
- Account Rank.
- Latency.
- Party size.
- Queue time.
- Equipment compatibility при необходимости.

Не дробить очереди по каждому отдельному званию.

---

# 60. Backend \& Persistence

Production-платформа — Linux x64.

Основная база данных — PostgreSQL.

Публичный API входа, профиля, лобби и матчмейкинга использует HTTPS + JSON. Игровой клиент вызывает его через libcurl с проверкой сертификата и имени сервера. Внутренний API регистрации экземпляров и приёма результатов использует HTTPS + Protobuf с аутентификацией сервера матча, дедлайнами запросов и ограниченными повторами.

Перспективные сущности:

- Accounts.
- Currency Definitions.
- Wallet Balances.
- Wallet Transactions.
- Item Definitions.
- Inventory Items.
- Store Offers.
- Purchase Orders.
- Payment Receipts.
- Reward Definitions.
- Reward Claims.
- Player Progression.
- Experience Transactions.
- Rank Definitions.
- Player Loadouts.
- Player Ratings.
- Active Boosters.
- Entitlements.
- Seasons.

Backend должен быть независим от:

- Vulkan.
- Qt.
- Rendering.
- Physics.
- Editor.

Dedicated Server формирует авторитетный результат и записывает его в устойчивую локальную очередь на постоянном томе хоста до отправки. После перезапуска отправитель подбирает неподтверждённые записи. Повторы используют тот же `match_id`. Backend в одной транзакции сохраняет итог и применяет награды один раз, затем подтверждает приём. Повтор того же итога получает подтверждение, а отличный итог с тем же ID отклоняется. Локальная запись удаляется после подтверждения. Проверить потерю ответа, недоступность Backend и перезапуск процесса между записью и подтверждением.

Не выдавать игровые награды на основании неподтверждённых клиентских сообщений.

Не разрабатывать полную production database до готовности игрового vertical slice.

---

# 61. Internal Game Content Tools

Studio может расширяться специализированными инструментами:

- Vehicle Editor.
- Weapon Editor.
- Material Editor.
- Skin Editor.
- Surface Editor.
- Destruction Editor.
- VFX Editor.
- Animation Editor.
- Game Mode Editor.
- Rank Editor.
- Reward Editor.
- Requirement Editor.
- Economy Simulator.
- Catalog Editor.
- Season Editor.

Каждый инструмент переиспользует:

- Document Model.
- Command History.
- Inspector.
- Asset Browser.
- Preview World.
- Validation.
- Forge.

Production administration отделяется от обычного редактора контента.

Studio не имеет неконтролируемого прямого доступа к production database.

---

# 62. AI \& Navigation

Боты используют тот же контракт управления, что и игроки.

Начальная функциональность:

- Navigation graph.
- Target selection.
- Steering.
- Basic combat.
- Objective behavior.

Перспективная:

- Perception.
- Utility AI.
- Dynamic navigation.
- Tactical decisions.
- Team coordination.

Навигация учитывает:

- Возможности различных шасси.
- Изменение проходимости.
- Разрушения окружения.

Боты и headless clients используются для нагрузочного тестирования.

Не создавать сложную AI-платформу до появления работающего игрового прототипа.

---

# 63. Replay System

Предпочтительная модель:

- Periodic snapshots.
- Events.
- Delta updates.
- Keyframes.
- Match metadata.
- Content revision.
- Protocol version.

Не полагаться исключительно на повтор пользовательских input-команд.

Повторы должны позволять восстанавливать значимое состояние карты, включая разрушения.

Первоначально реализовать техническую запись состояния.

Позднее:

- Replay viewer.
- Free camera.
- Match analysis.
- Bug reproduction.
- Performance replay.

---

# 64. Security

Все внешние данные считаются недоверенными.

Проверять:

- Network messages.
- Packages.
- File offsets.
- Compressed data.
- Resource sizes.
- JSON/TOML.
- External models.
- Resource references.
- Script arguments.
- Authentication tokens.
- Protocol versions.

Требования:

- Bounds checking.
- Integer overflow protection.
- Resource quotas.
- Authentication.
- Authorization.
- Rate limiting.
- Fuzzing.
- Controlled errors.

Не принимать сторонние игровые пакеты в официальном клиенте и серверной инфраструктуре.

Не разрешать произвольное выполнение внешнего нативного кода.

Подпись ресурсов не заменяет серверную авторитетность.

Клиентский античит не является приоритетом Foundation.

---

# 65. Official Content Distribution

Пользовательская поставка предназначена только для Windows.

Предусмотреть:

- Versioned release manifests.
- Content integrity.
- Signed manifests при самостоятельном распространении.
- Client/server compatibility.
- Incremental updates.
- Resumable downloads.
- Atomic update activation.
- File repair.
- Update recovery.
- Stable/Beta/Dev channels.

Не включать в пользовательскую поставку:

- Studio.
- Forge.
- Исходные карты.
- Исходные модели.
- Внутренние инструменты.
- Серверную логику, не требуемую клиенту.
- Необязательные отладочные данные.

Не разрабатывать собственный CDN и лаунчер преждевременно, если выбранная платформа распространения обеспечивает необходимые функции.

---

# 66. Server Deployment

Linux production:

- Dedicated Server.
- Game Backend.
- PostgreSQL.
- Matchmaking.
- Authentication.
- Metrics.
- Logs.
- Crash diagnostics.
- Automated deployment.

Предпочтительные варианты:

- Docker.
- systemd.

Окончательный выбор зависит от инфраструктуры.

Первоначальная единица развёртывания — отдельный процесс на матч. Matchmaking назначает доступный экземпляр и его endpoint. Матч хранит своё оперативное состояние в процессе. Сервер передаёт итог матча через устойчивую очередь по §60. Лимит экземпляров на хост определяется нагрузочными прогонами §67. При обновлении или выводе хоста из эксплуатации прекратить назначения новых матчей старым экземплярам, дать текущим матчам завершиться и дождаться подтверждения отправленных итогов. Matchmaking направляет новые сессии только в экземпляры с совместимыми версиями протокола и ревизиями контента.

Предусмотреть:

- Versioned configuration.
- Environment-specific settings.
- Secret management.
- Health checks.
- Graceful shutdown.
- Controlled restarts.
- Backup.
- Database migrations.
- Rollback strategy.
- Match draining при обновлении серверов.

Не внедрять Kubernetes и сложную распределённую инфраструктуру без обоснованной нагрузки.

---

# 67. Performance Targets

Предварительные цели:

| **Метрика** | **Ориентир** |
| --- | --- |
| Client platform | Windows x64 |
| Server platform | Linux x64 |
| Main resolution | 1920×1080 |
| Target FPS | 60+ |
| Additional target | 120+ FPS |
| Simulation rate | 60 Hz |
| Snapshot rate | 20–30 Hz |
| Initial match size | 12–16 players |
| Future match size | 32 players |
| Typical map | 256–512 м |
| Client RAM | До 4 ГБ как ориентир |
| Low VRAM | До 2 ГБ как ориентир |
| High VRAM | До 6 ГБ как ориентир |

Все значения являются предварительными.

Минимальную версию Windows и минимальный профиль Vulkan по §6.2 утвердить после проверки целевого оборудования.

Эталон для первого цикла измерений:

| Конфигурация | Сценарий и критерий |
| --- | --- |
| Windows-клиент: ориентир Intel Core i5-8400, GTX 1650, 16 ГБ RAM | 1920×1080, низкий пресет. p95 времени кадра ≤ 16,67 мс на эталонной карте с 16 машинами и разрушениями. |
| Linux-сервер: стартовый ориентир 4 vCPU и 8 ГБ RAM | 16 машин под управлением тестовых клиентов, симуляция 60 Гц. p95 времени тика ≤ 16,67 мс. Записывать p99 и число превышений бюджета. |

В Phase 0 выбрать доступные машины и записать фактические CPU, GPU, RAM, настройки VM, ОС и драйвер. Воспроизводимый сценарий для Phase 14 — одна карта MVP, до 16 машин, 8 сегментов, разрушаемых в одну секунду, 5 минут записи после 1 минуты прогрева. Прогонять один и тот же сценарий на клиенте и сервере и сохранять ревизии сборки и карты. Профиль Phase 1 из §42 проверяет корректность поведения. Приёмка производительности выполняется на сборке закрытой альфы.

Нагрузочная матрица Linux-сервера перед закрытой альфой:

| Сценарий | Что проверяем |
| --- | --- |
| 1, 2 и 4 параллельных матча до 16 участников каждый на одном Linux-хосте | Бюджет 16,67 мс при 60 Гц для каждого матча. Синхронизировать всплески разрушений по эталонному сценарию и измерять влияние соседних матчей. |
| Один матч на 32 участника | Запас по симуляции и репликации. Стресс-прогон будущего размера матча. |

Для каждого прогона сохранять p95/p99 длительности тика и долю тиков, превысивших бюджет, CPU хоста и процессов, RSS на матч, исходящий трафик на матч и хост, задержку доставки итогов в Backend. Допустимую долю превышений и запас ресурсов зафиксировать до приёмки. Лимит матчей выбирать по максимальной конфигурации, стабильно укладывающейся в эти критерии.

Измерять:

- CPU frame time.
- GPU frame time.
- Frame time percentiles.
- Server tick time.
- Tick overruns.
- Physics cost.
- Draw calls.
- Entity count.
- Active bodies.
- Allocation count.
- RAM.
- VRAM.
- Asset loading.
- Shader compilation stalls.
- Трафик на игрока и на матч, размер снимков и число их фрагментов, объём и возраст очереди надёжных сообщений.
- Destruction stress, включая взрывное обновление состояния при одновременных разрушениях и позднем входе.
- Editor responsiveness.
- Map compilation time.
- Incremental build time.

В Phase 8 определить численные бюджеты этих сетевых метрик на сцене для 16 участников и прогонах §42. Перед альфой проверить их при нескольких параллельных матчах. По результатам решить, нужна ли более сложная репликация.

Не ограничиваться средним FPS.

---

# 68. Testing Strategy

Обязательные направления:

- Unit tests.
- Integration tests.
- Headless tests.
- Serialization roundtrip.
- Golden files.
- Schema migration tests.
- Asset validation.
- Package validation.
- Resource lifetime tests.
- Threading tests.
- Physics tests.
- Networking tests.
- Editor command tests.
- Undo/Redo tests.
- Fuzzing.
- Performance benchmarks.

Санитайзеры:

- ASan на поддерживаемых конфигурациях.
- UBSan на поддерживаемых конфигурациях.
- TSan на поддерживаемых Linux-конфигурациях.

Критические интеграционные тесты:

1. Windows-generated asset ↔ Linux Runtime.
2. Windows client ↔ Linux server.
3. Studio map ↔ Compiled runtime map.
4. Editor World ↔ Simulation World.
5. Physics state ↔ Network snapshot.
6. Destruction state ↔ Late join.
7. Asset hot reload ↔ GPU resource lifetime.

Не заявлять о прохождении теста, если он не был запущен.

---

# 69. CI/CD

## Windows Runner

- MSVC.
- Engine build.
- Renderer build.
- Studio build.
- Forge build.
- Sandbox build.
- Game Client build.
- Local Server build.
- Unit tests.
- Integration tests.
- Asset compilation, включая DXC и spirv-val для профиля Vulkan по §27.
- Windows packaging.
- GPU tests при наличии подходящего runner.

## Linux Runner

- Закреплённый GCC + libstdc++ и базовое окружение Linux по §6.1.
- Shared Runtime build.
- Dedicated Server build.
- Backend build.
- Unit tests.
- Integration tests.
- Sanitizers.
- Headless simulation.
- Server load tests.
- Server packaging.
- Запуск релизного артефакта сервера в целевом базовом окружении без графических и аудиозависимостей.
- Загрузка серверного пакета из Windows CI и проверка коллизий по §21.

Не требовать macOS runners.

Для первого релиза Linux CI собирает сервер, Backend и headless-тесты.

Не предполагать наличие GPU в виртуальной машине без проверки.

Фиксировать версии зависимостей.

Переиспользовать доступную инфраструктуру сборщиков только после проверки ресурсов и прав доступа.

---

# 70. Coding Standard

- Modern C++20/23.
- RAII.
- Const correctness.
- Type safety.
- Explicit ownership.
- Threading contracts.
- Predictable errors.
- Testable components.
- Clear module boundaries.
- Minimal global state.
- No undefined behavior.

Не допускать:

- God objects.
- Singleton everywhere.
- Deep inheritance.
- Cyclic dependencies.
- Unbounded allocations.
- Unnecessary shared ownership.
- Excessive metaprogramming.
- Premature custom allocators.
- Premature lock-free architecture.
- Speculative abstractions.
- Duplicate competing implementations.
- Unmeasured optimization.

Документировать:

- API contracts.
- Ownership.
- Lifetime.
- Thread safety.
- Units.
- Formats.
- Expected errors.
- Limitations.

---

# 71. Documentation Architecture

Предварительная структура:

```
docs/
├── MASTER_PLAN.md
├── architecture/
│   ├── engine.md
│   ├── module-boundaries.md
│   ├── platform-policy.md
│   ├── memory.md
│   ├── threading.md
│   ├── world.md
│   ├── rendering.md
│   ├── physics.md
│   ├── destruction.md
│   ├── networking.md
│   └── security.md
├── studio/
│   ├── architecture.md
│   ├── document-model.md
│   ├── world-editor.md
│   ├── prefab-system.md
│   └── play-in-editor.md
├── formats/
│   ├── conventions.md
│   ├── asset-formats.md
│   ├── map-format.md
│   ├── package-format.md
│   └── versioning.md
├── game/
│   ├── concept.md
│   ├── vehicles.md
│   ├── combat.md
│   ├── modes.md
│   ├── cosmetics.md
│   ├── economy.md
│   └── progression.md
├── backend/
├── contracts/
├── adr/
├── benchmarks/
└── roadmap/
```

Каждый контракт имеет один canonical source of truth.

Не дублировать весь Master Plan в каждом документе.

AGENTS.md содержит краткие обязательные правила, команды и ссылки на соответствующую документацию.

---

# 72. Architecture Decision Records

Минимальные ADR:

- C++ standard.
- Platform policy.
- Build system.
- Dependency management.
- Module boundaries.
- Engine/Game separation.
- Shared Runtime.
- Graphics backend.
- Studio viewport integration.
- Coordinate conventions.
- World architecture.
- Memory ownership.
- Threading model.
- Asset identity.
- Source/Runtime/Network separation.
- Package architecture.
- Physics backend.
- Cross-platform collision resources.
- Networking architecture.
- Closed content distribution.
- Game/Backend separation.

ADR содержит:

- Status.
- Context.
- Decision.
- Alternatives.
- Consequences.
- Validation criteria.
- Reconsideration criteria.

Отдельно маркировать:

- Accepted.
- Proposed.
- Experimental.
- Superseded.

Не выдавать неподтверждённое решение за окончательно проверенную архитектуру.

---

# 73. Roadmap

## Phase 0 — Architecture \& Repository Foundation

Цель: согласованный фундамент.

Задачи:

- Инициализация репозитория по §79 или проверка существующего состояния.
- AGENTS.md.
- Platform Policy.
- Module boundaries.
- Dependency strategy.
- CMake targets.
- CMake presets.
- Test infrastructure.
- CI foundation.
- ADR.
- Risk register.

Критерий:

- Минимальная Windows-сборка работает.
- Минимальная Linux headless-сборка работает в целевом окружении. Версии GCC и libstdc++ и базовый образ закреплены по §6.1.
- Определены границы Shared Runtime.
- Зафиксированы открытые решения и доступные эталонные конфигурации по §67.

---

## Phase 1 — Architecture Risk Spikes

Цель: проверить самые дорогие технические риски до масштабной реализации.

Прототипы:

1. Инициализация Vulkan и вывод треугольника из HLSL, скомпилированного DXC в SPIR-V.
2. Qt Quick/QML + Vulkan viewport на том же рендерере, с QML-оверлеем и проверкой композиции по §29.
3. Windows/Linux Shared Runtime build.
4. Jolt initialization на обеих платформах.
5. Cross-platform collision resource.
6. Управление гусеничной и колёсной машиной на полигоне по §48.
7. Windows client ↔ Linux server: прямой UDP через GameNetworkingSockets, нумерованный ввод, снимки, надёжная загрузка состояния и меняющаяся коллизия по §42.
8. Source map serialization roundtrip.
9. GPU resource lifetime.
10. Asset format compatibility.

Критерий:

- Пройдены проверки Vulkan по §6.2 и сохранены базовые замеры.
- Подтверждена интеграция Studio.
- Подтверждён headless server.
- Проверена переносимость необходимых ресурсов.
- Выполнены прогоны §42 и §48, сохранены результаты и приняты решения по выявленным рискам.

Прототипы должны оставаться минимальными.

Не превращать технические эксперименты в конкурирующие production implementations.

---

## Phase 2 — Engine Core \& World

Реализация:

- Core.
- Logging.
- Errors.
- Time.
- Platform services.
- Memory foundation.
- Basic jobs.
- ECS.
- World.
- Entity identifiers.
- Transform hierarchy.
- Component registry.
- Scene serialization.

Критерий:

- Независимые миры создаются и уничтожаются.
- Базовая сцена сохраняется и загружается.
- Shared Runtime работает на Windows и Linux.
- Тесты жизненного цикла проходят.

---

## Phase 3 — Rendering Foundation

Реализация:

- Vulkan renderer.
- SDL3 surface в Sandbox и offscreen-композиция в Qt Quick для Studio.
- GPU memory.
- Synchronization.
- Swapchain.
- Mesh rendering.
- Camera.
- Textures.
- Basic materials.
- Lighting.
- Debug drawing.

Критерий:

- Sandbox отображает трёхмерную сцену.
- GPU resources корректно освобождаются.
- Renderer интегрируется в Studio.

---

## Phase 4 — Studio Foundation \& Map Editor

Реализация:

- Qt Quick / QML application.
- Workspace.
- Document model.
- Viewport.
- World hierarchy.
- Inspector.
- Camera.
- Selection.
- Transform gizmos.
- Grid snapping.
- Save/Load.
- Undo/Redo.

Критерий:

- Разработчик создаёт и редактирует сцену без изменения C++.
- Документ сохраняется и восстанавливается.
- Studio использует общий Runtime.

---

## Phase 5 — Forge, Assets \& Prefabs

Реализация:

- Asset UUID.
- Asset Registry.
- Asset Browser.
- glTF import.
- Texture processing.
- Компиляция HLSL через DXC в SPIR-V и проверка модулей по §27.
- Prefabs.
- Dependency graph.
- Asset validation.
- Incremental compilation.
- Runtime resources.
- Map Compiler.
- Минимальный headless-загрузчик серверного пакета карты.

Критерий:

- Модель импортируется в Studio.
- Создаётся prefab.
- Prefab размещается на карте.
- Карта компилируется.
- Выполнена промежуточная контрольная точка §74: Sandbox и Linux headless-загрузчик открывают свои пакеты одной ревизии карты.

---

## Phase 6 — Physics \& Play in Editor

Реализация:

- Jolt.
- Physics bodies.
- Collision shapes.
- Physics materials.
- Fixed timestep.
- Contact events.
- Physics inspector.
- Collision visualization.
- Separate Simulation World.
- Play in Editor.

Критерий:

- Разработчик создаёт физическую сцену.
- Запускает симуляцию в Studio.
- Останавливает её без повреждения исходного документа.

---

## Phase 7 — Dynamic World \& Destruction

Реализация:

- Pre-fractured assets.
- Damageable segments.
- Stable fragment IDs.
- Collision updates.
- Cosmetic debris.
- Destruction events.
- Destruction authoring.
- World state restoration.

Критерий:

- Разрушаемый объект создаётся в Studio.
- Разрушается в Runtime.
- Изменяет проходимость.
- Восстанавливается при перезапуске карты.

---

## Phase 8 — Networked Runtime

Реализация:

- Dedicated Server.
- Linux headless runtime.
- Transport.
- Connections.
- Network IDs.
- Input commands.
- Snapshots.
- Replication.
- Interpolation.
- Prediction foundation.
- Late join.
- Network diagnostics.

Критерий:

- Windows-клиенты подключаются к Linux-серверу.
- Значимое состояние мира согласовано.
- Разрушения синхронизируются.
- Сервер не зависит от графики.

---

## Phase 9 — Vehicle Technology

Реализация:

- Vehicle Control contract.
- Tracked locomotion.
- Wheeled locomotion.
- Suspension.
- Surface interaction.
- Turret control.
- Vehicle tuning.
- Prediction validation.

Критерий:

- Одна гусеничная и одна колёсная машина работают в общей сцене.
- Используют общий контракт управления.
- Корректно взаимодействуют с разрушаемым окружением.
- Поддерживают сетевую симуляцию.

---

## Phase 10 — Production Rendering \& Content Tools

Реализация:

- PBR.
- HDR.
- Tone mapping.
- Shadows.
- Instancing.
- LOD.
- Materials.
- Decals.
- Particles.
- Audio foundation.
- Lighting tools.
- Material tools.
- Quality profiles.
- Asset optimization.
- KPAK production candidate.

Критерий:

- Studio позволяет создать визуально законченную карту.
- Forge компилирует контент.
- Runtime отображает карту.
- Производительность измерена на целевом оборудовании.

---

## Phase 11 — Game Vertical Slice

Реализация:

- Combat.
- Weapons.
- Health.
- Damage.
- Respawn.
- Teams.
- Team Deathmatch по §50.
- HUD.
- Гусеничная техника.
- Колёсная техника.
- Destruction.
- Multiplayer session.

Критерий:

- Игроки подключаются.
- Управляют техникой.
- Сражаются.
- Разрушают окружение.
- Завершают матч.
- Сервер формирует авторитетный результат.

---

## Phase 12 — Content \& Gameplay Expansion

Реализация:

- Additional vehicles.
- Weapons.
- Equipment.
- Gameplay Effects.
- Team roles.
- Skins.
- Cosmetic effects.
- Basic bots.

Критерий:

- Новый контент добавляется преимущественно через данные и Studio.
- Не требуется фундаментальный рефакторинг Engine для каждой игровой механики.

---

## Phase 13 — Accounts, Economy \& Progression

Реализация:

- Accounts.
- Wallet.
- Ledger.
- Inventory.
- Catalog.
- Rewards.
- Currency registry.
- Credits.
- Rank progression.
- XP.
- Requirement System.
- Loadouts.
- Cosmetic ownership.
- Basic store.

Критерий:

- После матча начисляются XP и валюта.
- Игрок получает новое звание.
- Открывает контент.
- Приобретает и использует предметы.
- Операции выполняются авторитетным Backend.

---

## Phase 14 — Product Infrastructure \& Closed Alpha

Реализация:

- Authentication.
- Matchmaking.
- Linux deployment.
- Monitoring.
- Official distribution.
- Content manifests.
- Updates.
- Telemetry.
- Crash reporting.
- Security hardening.
- Load tests.
- Optimization.
- Additional maps.
- Balancing.

Критерий:

- Пользователь устанавливает Windows-игру.
- Подключается к Linux-серверу.
- Играет.
- Получает награды.
- Обновляет официальный клиент.
- Поставляемый клиент содержит только публичные компоненты.
- Состав соответствует §76, результаты эталонного прогона сохранены по §67.

---

## Phase 15 — Siege

После первого закрытого теста реализовать Siege с асимметричными задачами и динамическими целями. Критерий готовности — команда завершает матч по правилам Siege, а сервер согласованно обновляет цели и состояние проходов для подключённых игроков и игроков, вошедших позднее.

---

# 74. First Technology Milestone

Промежуточная контрольная точка в конце Phase 5:

1. В Studio создаётся карта из примитивов, сохраняется и открывается повторно со стабильными ID объектов.
2. Windows Forge за один прогон компилирует клиентский и серверный пакеты с общей ревизией карты.
3. Windows Sandbox показывает клиентскую карту. Linux headless-загрузчик принимает серверный пакет и проверяет ревизию, ID объектов и данные статической коллизии.

Полный технологический этап после Phase 7:

1. Запускается KinetiK Studio.
2. Создаётся проект.
3. Создаётся карта.
4. Импортируется 3D-модель.
5. Назначается материал.
6. Добавляется коллизия.
7. Объект сохраняется как prefab.
8. Prefab размещается на карте.
9. Карта сохраняется.
10. Forge компилирует ресурсы.
11. Sandbox загружает карту.
12. Studio запускает Play in Editor.
13. Физические объекты симулируются.
14. Разрушаемый объект изменяет проходимость.
15. Исходный документ карты сохраняет корректное состояние.

Это первый полноценный технологический milestone.

В этот момент аккаунты, экономика, звания, магазин и платежи не требуются.

---

# 75. First Networked Milestone

Сценарий:

- Один Linux Dedicated Server.
- Два Windows-клиента.
- Одна карта, созданная в Studio.
- Одна гусеничная машина.
- Одна колёсная машина.
- Одно вооружение.
- Один разрушаемый объект.

Игроки:

- Подключаются.
- Управляют техникой.
- Стреляют.
- Наносят урон.
- Разрушают объект.
- Видят согласованное состояние мира.

Проверяется:

- Authoritative simulation.
- Prediction.
- Reconciliation.
- Cross-platform serialization.
- Collision consistency.
- Destruction replication.
- Late join.
- Resource compatibility.

Это важнее количества реализованных игровых режимов и контента.

---

# 76. First Game MVP

Состав MVP для первого закрытого теста после vertical slice:

- 12–16 игроков.
- 2 карты.
- Гусеничная техника.
- Колёсная техника.
- До 6 конфигураций шасси.
- До 5 видов вооружения.
- Один командный режим — Team Deathmatch.
- Сегментная разрушаемость.
- Базовый HUD.
- Визуальные эффекты.
- Звук.
- Аккаунты.
- Credits.
- Инвентарь.
- Звания.
- Базовые скины.
- Dedicated Server.
- Windows Client.
- Linux Server.

На плейтесте MVP проверить ориентиры исполнения из §2. Игрок после первого возрождения находит противника и выполняет первый манёвр и выстрел без подсказки разработчика, различает попадание и промах по обратной связи и понимает причину завершения матча. Повторить на обоих типах техники.

Количество контента является ориентиром.

Не увеличивать объём до подтверждения работоспособности технологического фундамента.

---

# 77. Definition of Done

Задача завершена, если:

- Реализована работающая функциональность.
- Соблюдены архитектурные контракты.
- Код собирается.
- Добавлены необходимые тесты.
- Проверены ошибки.
- Управление временем жизни корректно.
- Не нарушены зависимости модулей.
- Нет необоснованных зависимостей.
- Обновлена документация.
- Известные ограничения описаны.
- Изменения логически целостны.

Если сборка или тесты не запускались, указать конкретную причину.

Не считать заглушки завершённой функциональностью.

Не выдумывать результаты тестирования.

---

# 78. Правила работы Codex

До изменений:

1. Изучить фактический репозиторий.
2. Прочитать AGENTS.md.
3. Проверить Git status.
4. Изучить CMake.
5. Изучить документацию.
6. Изучить зависимости.
7. Изучить тесты.
8. Сопоставить проект со спецификацией.
9. Выявить противоречия.
10. Определить минимальный следующий этап.

Не предполагать, что репозиторий пустой.

Не удалять работающий код без анализа.

Не откатывать пользовательские изменения.

Не перезаписывать актуальные требования AGENTS.md.

Не оставлять конкурирующие реализации после завершённой миграции без причины.

Не выполнять force push, удаление веток и другие необратимые операции без разрешения.

При параллельной работе агентов:

- Разделять ответственность.
- Согласовывать контракты.
- Назначать владельцев общих API.
- Координировать изменения CMake.
- Проверять интеграцию.

Если используется Graphify:

- Использовать индекс для навигации.
- Актуализировать после значимых изменений.
- Не считать индекс заменой анализа исходного кода.

Не передавать агентам весь Master Plan для каждой локальной задачи.

Использовать AGENTS.md, документацию конкретного модуля и краткий task context.

---

# 79. Первое задание Codex

Не начинать массовую реализацию всех подсистем.

Выполнить Phase 0.

## A. Исходное состояние и инициализация

- Проверить наличие Git-репозитория, исходников и сборочных файлов. Исходное состояние плана — каталог с `PLAN.md`.
- Если в каталоге есть только план, инициализировать локальный репозиторий и подготовить минимальную структуру, указанную в разделе C. Если исходники уже есть, проверить модули, сборку, зависимости и тесты перед изменениями.
- Зафиксировать исходное состояние и открытые риски.

## B. Architecture

- Зафиксировать Windows Client / Linux Server policy.
- Определить Shared Runtime.
- Определить Windows-only modules.
- Определить Engine/Studio/Forge/Game/Backend boundaries.
- Подготовить dependency graph.
- Определить World architecture.
- Определить ownership contracts.
- Определить базовые соглашения.
- Зафиксировать Source/Runtime/Network separation.
- Определить архитектуру Studio.
- Определить Asset Pipeline.
- Подготовить ADR.

## C. Infrastructure

- Создать или актуализировать AGENTS.md.
- Подготовить CMake и два минимальных исполняемых таргета: Windows Sandbox и Linux headless Server, оба используют минимальный Shared Runtime.
- Подготовить Windows/Linux CMake presets, проверку запуска через CTest и одинаковые команды для локальной сборки и CI.
- Собрать и запустить оба таргета на соответствующих платформах. При отсутствии среды зафиксировать блокер и статус непроверенной сборки.
- Записать фактические эталонные конфигурации по §67.

## D. Risk Spikes

Подготовить конкретный план проверки:

- Запуск Vulkan и базовые замеры по §6.2.
- Интеграция Vulkan во viewport Qt Quick и проверка композиции QML по §29.
- Компиляция HLSL в SPIR-V и валидация по §27.
- Jolt.
- Windows/Linux serialization.
- Cross-platform collision data.
- Windows/Linux networking, коррекции движения, синхронизация коллизий и позднее подключение по §42.
- Управление гусеничной и колёсной техникой на полигоне по §48.
- GPU resource lifetime.
- Map serialization.

Для утверждённого Vulkan проверить выполнимость требований §6.2. Остальных технологических кандидатов утверждать по результатам соответствующих проверок.

## E. Roadmap

- Подготовить задачи следующей фазы.
- Определить зависимости.
- Определить критерии готовности.
- Определить блокеры.
- Отделить обязательные решения от экспериментальных.

## Итоговый отчёт

Предоставить:

- Фактическое состояние репозитория.
- Архитектурные проблемы.
- Принятые решения.
- Рассмотренные альтернативы.
- Изменённые файлы.
- Проверенные зависимости.
- Результаты сборок.
- Результаты тестов.
- Блокирующие проблемы.
- Открытые решения.
- Технические риски.
- Следующий конкретный этап.

Не начинать разработку полноценной игры, экономики, магазина и платёжной инфраструктуры.

---

# 80. Финальная цель

Создать собственную внутреннюю технологическую платформу, на которой дальнейшая разработка игры будет преимущественно производством контента и развитием игровых механик.

KinetiK должна позволять:

- Создавать карты без изменения C++.
- Импортировать модели.
- Настраивать материалы.
- Создавать физические объекты.
- Создавать разрушаемые конструкции.
- Запускать сцены в Studio и Sandbox.
- Компилировать ресурсы для Windows и Linux.
- Использовать общий Runtime симуляции.
- Выполнять авторитетную симуляцию на Linux-серверах.
- Развивать Windows-клиент.
- Добавлять технику, оружие и режимы.
- Расширять косметику.
- Развивать экономику и прогрессию.
- Выпускать только официальный контент.
- Обновлять игру без потери пользовательских данных.
- Масштабировать продукт без фундаментального переписывания движка при каждом расширении.

Основной результат проекта — не количество написанных строк и созданных подсистем, а проверяемый, устойчивый и расширяемый технологический фундамент.
