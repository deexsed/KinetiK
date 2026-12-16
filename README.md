# KinetiK

Движок и инструменты для BTR: Build to Roll. [Проверки Phase 7](docs/roadmap/phase-7.md) охватывают создание проекта, сборку карты и разрушение подготовленных сегментов.

[Сетевая сессия Phase 8](docs/roadmap/phase-8.md) позволяет запустить Sandbox с авторитетным сервером, проверить поздний вход и воспроизвести нагрузку на 16 подключений.

[Полигон Phase 9](docs/roadmap/phase-9.md) запускает две машины BTR в одной сетевой сцене. Можно наблюдать автоматический заезд или занять место водителя.

[Проверки Phase 10](docs/roadmap/phase-10.md) описывают настройки качества, проверку света и материалов в Studio и локальный замер на 16 машинах.

[Сетевой матч Phase 11](docs/roadmap/phase-11.md) описывает запуск Team Deathmatch и проверку победы по очкам, победы по времени и ничьей. Для `--tdm` укажите `--result-db` с путём к локальной [очереди результатов](docs/adr/0037-match-results.md). Сетевая сборка сервера загружает SQLite 3.55.0 через CMake. Для Linux доступна [доставка итогов в PostgreSQL по mTLS](docs/adr/0038-result-delivery.md).

[Phase 12. Состав машин в Studio и матч ботов](docs/roadmap/phase-12.md) показывает, как назначить технику, экипировку и оформление, проверить экспорт и запустить локальный TDM.

[Phase 13. Аккаунты и магазин](docs/roadmap/phase-13.md) описывает сборку Linux Backend, миграции PostgreSQL, получение билетов, начисление наград и использование покупки в следующем матче.

[Phase 14. Закрытая альфа](docs/roadmap/phase-14.md) описывает подписанную Windows-игру, подбор игроков, Linux-слоты и проверку полного матча.

## Windows x64

Из x64 Native Tools Command Prompt, в корне проекта. В PATH нужны CMake 3.25+, Ninja и Bash из Git for Windows для сборки KTX-Software. Visual Studio устанавливает Ninja с компонентом C++ CMake Tools. Если команда `where ninja` его не находит, добавьте каталог `Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja` из установки Visual Studio в PATH текущей сессии.

```bat
chcp 65001 >nul
cmake --preset windows-debug
cmake --build --preset windows-debug
ctest --preset windows-debug
```

Используйте UTF-8 в консоли при первой конфигурации и при последующих сборках. Ninja распознаёт зависимости заголовков по локализованному префиксу MSVC `/showIncludes`. Если после изменения заголовка зависимые файлы не пересобираются, проверьте `ninja -C build/windows-debug -t deps`. Для объекта с включёнными заголовками ожидаются пути к ним. При нулевом числе зависимостей и повреждённом `msvc_deps_prefix` в `CMakeFiles/rules.ninja` сконфигурируйте чистый каталог с правильной кодировкой и пересоберите все цели.

Для RelWithDebInfo используйте `windows-dev` во всех трёх командах. Точка входа находится в `build/windows-debug/apps/sandbox/kinetik-sandbox.exe`, тест выполняет её напрямую.

### Разрушаемый объект в Studio

1. В меню **Project → New project…** выберите родительский каталог и имя нового проекта. Studio создаст `project.kinproj`, `assets/` и `maps/`. Для продолжения работы используйте **Project → Open project…** и откройте сохранённую карту через **Open…**.
2. Поместите glTF и связанные файлы в `assets/`. В **Assets → Import glTF…** импортируйте модель и назначьте её сущности. В инспекторе **Visual material** оставьте материал модели или выберите Chalk, Clay либо Graphite. Это меняет внешний вид экземпляра, не меняя трение и упругость.
3. Добавьте **Box Collider** и нажмите **Make destructible**. Введите **Health** и **Debris**, нажмите **Apply**. Ноль в **Debris** отключает обломки. Для стены из нескольких секций подготовьте по статической сущности на секцию под общим родителем. Сохраните родителя как prefab, разместите его и сохраните карту в `maps/`.
4. Нажмите **Play**, выберите секцию и используйте **Damage (25)** или **Break segment**. На паузе каждое нажатие выполняет один физический шаг. После разрушения исчезают меш и коллайдер секции. **Restart** восстанавливает конструкцию. **Stop** возвращает исходный документ.

### Физическая сцена в Studio

1. Создайте корневой объект пола. Задайте позицию (0, −0,25, 0) и полуразмеры Box Collider (2, 0,25, 2) в метрах. Без Rigid Body он останется неподвижным.
2. Создайте второй корневой объект на высоте 1,5 м. Добавьте Box Collider с полуразмерами (0,35, 0,35, 0,35), затем **Add rigid body**. Выберите **Dynamic** и нажмите **Apply**. Для быстрых тел доступен **Continuous collision**.
3. Нажмите **Play**. Зелёным показаны статические тела, оранжевым динамические, синим кинематические. Меш необязателен. Выберите объект в Hierarchy, чтобы увидеть координаты и скорость. Счётчик событий контакта относится к последнему шагу.
4. **Pause** приостанавливает мир. **Step** выполняет один шаг 1/60 секунды, **Resume** продолжает движение. **Restart** заново создаёт мир из исходного документа. **Stop** возвращает сцену, выделение и историю правок. Сохранение и редактирование доступны после остановки.

Подвижные тела должны быть корневыми. Не размещайте отдельный коллайдер под подвижным телом. Кинематическая скорость задаётся через API симуляции. [Проверки Phase 6](docs/roadmap/phase-6.md)

### Реестр ресурсов Forge

Windows CLI `assetc` регистрирует исходный файл, проверяет каталог ресурсов и находит путь по UUID. Выполните команды из корня репозитория, подставив каталог исходного контента и существующий относительный путь.

```powershell
cmake --build --preset windows-debug --target assetc
$assetc = './build/windows-debug/tools/forge/registry/assetc.exe'
$id = & $assetc register 'C:\Maps\Исходные ресурсы' 'Модели\Мост.glb'
& $assetc validate 'C:\Maps\Исходные ресурсы'
& $assetc inspect 'C:\Maps\Исходные ресурсы' $id
```

Добавляйте созданный файл `.asset.meta` в Git вместе с ресурсом. При переименовании или переносе перемещайте оба файла для сохранения UUID. [Формат метаданных](docs/adr/0018-forge-asset-registry.md) · [Состояние Phase 5](docs/roadmap/phase-5.md)

### Импорт геометрии glTF

Forge компилирует статическую геометрию из JSON glTF 2.0 в KMSH v7. Для каждого примитива он сохраняет исходную детализацию и до двух упрощённых вариантов с общими вершинами. После перехода с v6 пересоберите карты и модели из исходников. Укажите корень исходников, относительный путь к модели и выходной файл.

```powershell
cmake --preset windows-debug -B builds/forge
rtk err cmake --build builds/forge --target kinetik-forge-mesh
New-Item -ItemType Directory -Force temp/gltf-import
./builds/forge/tools/forge/mesh/kinetik-forge-mesh.exe temp/gltf-models Box/Box.gltf temp/gltf-import/Box.kmesh
```

Вместо `Box/Box.gltf` можно передать относительный путь к двоичной модели `.glb`. Команда записывает геометрию, индексы и номера материалов примитивов. [Контракт импорта](docs/adr/0020-static-gltf-geometry.md)

В Studio откройте **Assets → Folder…** и выберите корень исходных ресурсов. **Import glTF…** проверяет модель и её внешние буферы через Forge, затем создаёт метаданные ресурса рядом с исходным файлом. **Refresh** перечитывает каталог, а выбор строки показывает постоянный UUID. При запуске Studio каталог также можно указать через `--asset-root <каталог>`.

На вкладке **Hierarchy** выберите сущность и нажмите **Prefab → Save selection as prefab…**, чтобы сохранить её вместе с потомками. Команда **Prefab → Place prefab…** помещает сохранённое дерево в корень текущей сцены одной операцией Undo. [Формат исходного prefab](docs/adr/0021-source-prefabs.md)

В **Assets** можно импортировать статические модели glTF 2.0 в форматах `.gltf` и `.glb`. Чтобы связать сущность с моделью, выберите её в **Hierarchy**, затем выберите модель в **Assets** и нажмите **Assign mesh**. Карта и prefab сохраняют UUID меша. Для отрисовки укажите в Assets каталог, где зарегистрирована модель. Studio поддерживает материалы glTF `OPAQUE`, `MASK` и `BLEND` с внешними или встроенными через `bufferView` изображениями PNG/JPEG в слотах base color, metallic-roughness, normal, emissive и occlusion. Допускается общая ORM-текстура с затенением в R, шероховатостью в G и металличностью в B. Для normal map нужны UV и авторский `TANGENT`.

### Vulkan Sandbox и Studio

Проверка использует Vulkan SDK 1.4.363.1 и инструменты DXC, SPIRV-Tools и SPIRV-Cross из его каталога `Bin`. Перед запуском установите `VULKAN_SDK` в путь к SDK, если установщик ещё не обновил окружение текущего терминала. CMake загружает закреплённые исходники KTX-Software для сборки Forge и графического рантайма. Архив занимает около 203 МиБ. Для конфигурации нужен Bash из Git for Windows.

```powershell
$env:VULKAN_SDK = 'C:\VulkanSDK\1.4.363.1'
cmake --preset windows-dev -B build/phase1-graphics -DBUILD_TESTING=OFF -DKINETIK_VULKAN_SPIKE=ON
rtk err cmake --build build/phase1-graphics --target kinetik-sandbox-vulkan kinetik-phase1-bundles
$env:VK_LAYER_VALIDATE_SYNC = '1'
./build/phase1-graphics/apps/sandbox/kinetik-sandbox-vulkan.exe 300
./build/phase1-graphics/apps/sandbox/kinetik-sandbox-vulkan.exe 240 --exercise
```

Sandbox рисует два экземпляра импортированной Forge модели glTF через общий Vulkan-рендерер с перспективой, буфером глубины, 4× MSAA и направленным освещением. Forge импортирует нормали, генерирует KTX2 с mip-уровнями из PNG и компилирует визуальные материалы из JSON в FlatBuffers. Команда Sandbox `--exercise` меняет размер, сворачивает и восстанавливает окно, проверяет клик и Escape через очередь SDL, затем создаёт новое окно и рисует в нём 60 кадров. Окна Sandbox открываются на основном мониторе. Архивы `windows-client.zip` и `linux-server.zip` лежат в `build/phase1-graphics/phase1-bundles` и содержат общую ревизию коллизии.

По умолчанию Sandbox и Studio используют ресурсы из каталога сборки. Для запуска Sandbox с упакованными ресурсами пересоберите и распакуйте клиентский архив. Аргумент `--resources` принимает каталог, в котором лежат `triangle.kmesh`, `triangle-*.kmat`, `triangle-albedo.ktx2` и шейдеры `triangle-lit.*.spv` и `debug-line.*.spv`.

```powershell
$clientResources = 'build/phase1-graphics/unpacked-windows-client'
Expand-Archive -LiteralPath build/phase1-graphics/phase1-bundles/windows-client.zip -DestinationPath $clientResources -Force
./build/phase1-graphics/apps/sandbox/kinetik-sandbox-vulkan.exe 300 --resources $clientResources
```

Для сборки Studio добавьте `-DKINETIK_STUDIO_SPIKE=ON -DCMAKE_PREFIX_PATH=C:/Qt/6.12.1/msvc2022_64` к конфигурации и соберите `kinetik-studio-spike`. При запуске добавьте `bin` этого Qt SDK в PATH. Studio открывает и сохраняет исходные JSON-сцены, позволяет создавать и удалять сущности, менять позицию и родителя, выполнять Undo и Redo. Выделенная сущность показана маркером во viewport. Аргумент `--scene <файл>` открывает сцену сразу при запуске. [Состояние Phase 4](docs/roadmap/phase-4.md)

Для воспроизведения прогонов Studio с нулём ошибок синхронизации соберите Qt 6.12.1 с проверенным патчем через `tools/build-phase1-qt.ps1` и передайте путь к полученному SDK в `CMAKE_PREFIX_PATH`. [Сборка SDK](docs/adr/0004-shared-vulkan-viewport.md#воспроизведение-исправления-qtbase)

Команда Studio `--exercise` проверяет создание и редактирование через UI, Undo/Redo, сохранение и открытие, фокус viewport и F3. Затем она меняет размер, скрывает, показывает и пересоздаёт нативное окно. Для проверки масштабирования повторите прогон с `QT_SCALE_FACTOR=1.5`. Ошибки Khronos Validation приводят к ненулевому коду выхода. Результаты и версия Qt приведены в [проверках Phase 1](docs/roadmap/phase-1.md).

В Sandbox и Studio клавиша F3 переключает отладочные оси и метровую сетку, когда viewport принимает клавиатурный ввод. В Studio сетка включена при обычном запуске. Для Sandbox её можно включить сразу флагом `--debug-draw`. Линии учитывают буфер глубины сцены.

В Studio перетаскивание правой кнопкой вращает камеру вокруг точки фокуса, средней — сдвигает вид. Колесо приближает и отдаляет. Кнопка **Frame** и клавиша F центрируют выделение, Home возвращает исходный вид. [Управление камерой](docs/adr/0014-studio-editor-camera.md)

Перетащите цветную стрелку выделенной сущности левой кнопкой для перемещения по мировой оси. **Snap 1 m** привязывает итоговую координату вдоль этой оси к метровой сетке. Отпускание мыши сохраняет перемещение одной командой Undo. Escape отменяет перетаскивание. [Контракт перемещения](docs/adr/0015-studio-translate-gizmo.md)

Переключайте инструменты кнопками **Move**, **Rotate** и **Scale** или клавишами W, E и R во viewport. Кольца поворачивают выделение вокруг локальных осей, кубики меняют локальный масштаб. Инспектор в каждом режиме редактирует соответствующие три компоненты. Углы вводятся в градусах. Кнопка **Apply** записывает одну команду Undo. Escape отменяет жест, а отпускание мыши сохраняет его одной командой. [Контракт поворота и масштаба](docs/adr/0016-studio-local-transform-gizmos.md)

Studio сохраняет размер обычного окна, **Guides** и **Snap 1 m** в пользовательских настройках. При следующем запуске окно размещается на основном мониторе. [Контракт настроек](docs/adr/0017-studio-workspace-settings.md)

Для CPU-трассы сконфигурируйте нужную сборку с `-DKINETIK_TRACY=ON` и используйте Tracy 0.15.0 на `127.0.0.1`. Инструменты и команды локального анализа перечислены в [AGENTS.md](AGENTS.md).

## Linux x86-64

Из корня проекта с доступом к Docker Engine в режиме Linux containers. Сборка внутри контейнера использует те же CMake presets, запускает CTest в Release и под ASan/UBSan. Второй вызов запускает установленный бинарник в отдельном headless-образе без сети.

```sh
docker build --platform linux/amd64 -f deployment/linux/Dockerfile -t kinetik-server:phase1 .
docker run --rm --network none kinetik-server:phase1
```

Список исходников для сборки Linux-сервера задаёт [`.dockerignore`](.dockerignore). При добавлении цели или общего заголовка проверьте, что они входят в контекст сборки. В финальный образ копируются только сервер и лицензия GameNetworkingSockets.

При нестабильном доступе к GitHub можно передать BuildKit готовые исходники зависимостей через `--build-context deps=temp/phase10/docker-sources` в команде `docker build`. Положите распакованные деревья в подкаталоги `blake3`, `entt`, `flatbuffers`, `jolt`, `kinetik_lz4`, `kinetik_sqlite`, `kinetik_zstd` и `nlohmann_json`. Используйте только доверенные исходники, заранее сверенные с коммитами или SHA-256 из CMake. Локальная подстановка обходит проверку FetchContent и выполняет сценарии сборки из этих каталогов.

Без подстановки Release загружает зависимости по закреплённым версиям. Сборка с санитайзерами повторно использует исходники Release и компилирует их отдельно. Для базового образа, системных пакетов и GameNetworkingSockets по-прежнему нужен доступ к сети или кэш Docker.

Для нативной сборки с GCC 14, CMake 3.25+ и Ninja задайте один из двух presets во всех командах.

```sh
cmake --preset linux-server-release
cmake --build --preset linux-server-release
ctest --preset linux-server-release
```

Для запуска с санитайзерами используйте `linux-server-sanitize`.

Для проверки Windows Forge артефакта соберите также Docker target `build` и примонтируйте каталог с `.kcol` на чтение. `kinetik-collision-check` проводит физические запросы Jolt. `kinetik-game-server --collision` загружает те же данные и печатает UUID карты, ревизию и число коробок.

## Пакеты карты

Для проверки разрушений создайте отдельный проект командой `kinetik-studio-spike --exercise --exercise-project <new-directory>`. Скопируйте в его `assets/` файлы тестовой модели Box.gltf и её буфер без метаданных. Повторите запуск с тем же каталогом и параметрами `--exercise-import <absolute-path-to-Box.gltf> --exercise-map-output <new-scene.json>`. Сценарий сохраняет два статических сегмента и подвижный груз, проверяет фрагменты в кадре и восстановление после Restart.

Для автоматической проверки импорта используйте отдельный каталог с моделью и зависимостями без метаданных. Команда создаёт метаданные и сохраняет сцену с двумя экземплярами. Для проверки пикселей используйте Avocado.gltf или Lantern.gltf из тестовых моделей либо их версии Avocado.glb и Lantern.glb.

```text
kinetik-studio-spike --exercise --asset-root <directory> --exercise-import <absolute-gltf-path> --exercise-map-output <new-scene.json>
```

Сохраните сцену в Studio. Для серверной коллизии добавьте компонент **Box Collider** в инспекторе и укажите локальные полуразмеры. Forge использует UUID из реестра, компилирует материалы glTF с учётом `alphaMode` и `alphaCutoff` и включает KTX2 в клиентский пакет.

```text
kinetik-forge-map <scene.json> <asset-root> <new-output-directory>
kinetik-sandbox-vulkan --map <new-output-directory>/windows-client.kpak
kinetik-game-server --map <new-output-directory>/linux-server.kpak
```

Для локальной проверки можно передать каталоги `windows-client` и `linux-server` из той же сборки. Для переноса достаточно соответствующего файла [KPAK](docs/adr/0034-kpak.md).

Параметр `--render-scale` задаёт целочисленный процент внутреннего разрешения от 50 до 100. Например, `--size 1920x1080 --render-scale 75` даёт внутренний кадр 1440×810. По умолчанию рендер идёт в полном разрешении. В журнале `render_extent` и `swapchain` показывают оба размера.

В Sandbox параметр `--size 1920x1080` задаёт начальный размер окна. Фактический размер в пикселях указан в строке `swapchain=`. Параметр `--quality low|medium|high|ultra` выбирает профиль, по умолчанию действует High. Через `--music "Музыка карты.wav"` можно запустить зацикленную дорожку. Микшер принимает локальный RIFF/WAVE PCM16 с одним или двумя каналами, частотой от 8 до 96 кГц и без дополнительных секций. [Контракт аудио](docs/adr/0035-client-audio.md)

Запустите Forge и Sandbox на Windows, а `kinetik-game-server` на Linux. Сверьте `map=`, `revision=` и строки `entity=` в выводе обоих рантаймов. Сервер также печатает количество статических, динамических и кинематических тел, разрушаемых сегментов и физических материалов. После перехода на KMAP v9 пересоберите оба пакета из исходной сцены. Оба пакета содержат одинаковый `collision.kcol`. В Sandbox клавиша F3 переключает показ коллайдеров, параметр `--debug-draw` включает их при запуске. [Контракт пакетов](docs/adr/0022-map-packages.md)

На контрольной карте Box команда `kinetik-package-destruction-check <package> <snapshot.kdst>` проверяет проходимость обоих сегментов и создаёт [снимок разрушений](docs/adr/0027-destruction-state.md). Если файл уже существует, проверка читает его и сравнивает с ожидаемым результатом. Передайте один и тот же файл в Sandbox и Server через `--destruction <snapshot.kdst>` вместе с соответствующим `--map`. Запуск без снимка загружает исходную карту. Снимок хранит только состояние сегментов, позы подвижных тел берутся из карты.

Выбирайте новые выходные каталоги с общим родителем, чтобы повторно использовать `.forge-cache` рядом с пакетами. Forge печатает `meshes_rebuilt`, `meshes_reused` и `textures`. Изменение содержимого внешнего буфера или изображения пересобирает связанные модели. Удаление кеша инициирует полную пересборку ресурсов.

[Политика платформ](docs/architecture/platform-policy.md) · [Границы модулей](docs/architecture/module-boundaries.md) · [Статус Phase 0](docs/roadmap/phase-0.md) · [Проверки Phase 1](docs/roadmap/phase-1.md)
