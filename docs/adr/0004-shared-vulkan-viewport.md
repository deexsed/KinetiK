# ADR 0004 · Общий Vulkan Renderer для Sandbox и Studio

**Статус** Принято для Phase 1 на RTX 3090 Ti. Studio подтверждена с исправлением QtBase 6.12.1, описанным ниже.

Минимальный профиль Windows Phase 1 включает Vulkan 1.3, очередь graphics/present, `VK_KHR_swapchain`, поддержку 4× MSAA для выбранного цветового attachment и ненулевое число valid timestamp bits для GPU-замеров. Sandbox создаёт instance и устройство, запрашивая только этот базовый профиль. Для Studio проверен `R8G8B8A8_UNORM` с отдельным однообразцовым изображением, доступным как sampled image. DXC и SPIRV-Tools используют `vulkan1.3`. Проверенный профиль конкретного GPU и версии инструментов приведены в [Phase 1](../roadmap/phase-1.md).

Renderer заимствует физическое и логическое устройство и записывает одну и ту же отрисовку в любом подходящем command buffer. Два прохода используют 4× MSAA с аппаратным resolve в однообразцовое изображение. SDL3 выделяет swapchain и использует финальный layout `PRESENT_SRC_KHR`. Qt Quick владеет устройством, очередью, основным command buffer и swapchain. На потоке scene graph viewport выделяет своё offscreen-изображение и отдаёт его QML как не владеющую Vulkan-изображением текстуру с финальным layout `SHADER_READ_ONLY_OPTIMAL`. Рендеринг viewport и композиция идут в одном command buffer до и во время основного прохода Qt Quick. Перед записью вне Qt QML рендера используется `beginExternalCommands`, затем запрашивается текущий command buffer.

Перед перезаписью изображения зависимость render pass упорядочивает предыдущее чтение текстуры в fragment stage и предыдущие операции color attachment. Перед выборкой нового содержимого цветовые записи видимы fragment stage. GPU timestamp queries привязаны к frame slot Qt Quick. Приложения удерживают Vulkan-объекты до завершения команд. В прототипе пересоздание целей и выход используют `vkDeviceWaitIdle`. Стоимость ожидания требует отдельной оценки перед переносом в рабочий редактор.

Трассы `VK_LAYER_LUNARG_api_dump` из Vulkan SDK 1.4.363.1 на RTX 3090 Ti подтверждают путь композиции. Для каждого записанного offscreen-изображения attachment рендерера и `COMBINED_IMAGE_SAMPLER` Qt Quick ссылаются через свои `VkImageView` на один `VkImage`. Память изображений имеет только `DEVICE_LOCAL` и не отображается в адресное пространство CPU. В записанных вызовах нет `vkCmdCopyImageToBuffer` и `vkCopyImageToMemory`. В первом кадре оба render pass записаны в один command buffer.

Трасса `build/phase1-studio-api-path.vulkan.log` содержит три показа кадра и заканчивается по тайм-ауту после вывода `validation_errors`. Ограниченная трасса `build/phase1-studio-api-path-limited.vulkan.log` содержит два показа и доходит до `vkDestroyInstance`. В этом прогоне вызов сценария ввода завершился ошибкой. Для приёмки ввода и жизненного цикла используются отдельные прогоны с синхронизационной валидацией без API dump.

Qt 6.12.0 воспроизводит `VUID-VkImageCreateInfo-initialLayout-12478` на чистом QML с Controls. Qt 6.12.1 меняет исходный layout оптимально размещённых текстур на `UNDEFINED`. Отдельный воспроизводимый sync hazard в Qt QRhi относится к переходу swapchain-изображения из `UNDEFINED` в `PRESENT_SRC_KHR` при пустом кадре. Он остаётся в официальной 6.12.1. Диагностика работает с включённой синхронизационной валидацией. [Исходник Qt 6.12.1](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qrhivulkan.cpp)

## Кэш графических конвейеров

В Sandbox один `PipelineCache` принадлежит сеансу логического устройства Vulkan. При изменении размера окна и замене swapchain новый рендерер использует тот же кэш. После пересоздания устройства создаётся пустой кэш. В Studio узел viewport владеет кэшем и передаёт его рендереру миниатюр на том же устройстве и потоке. Рендереры заимствуют кэш до своего уничтожения. Данные драйвера остаются в памяти процесса.

Счётчики Sandbox накапливаются за время жизни кэша. `pipelines_created` показывает число успешно созданных графических конвейеров, `pipeline_feedback` учитывает ответы с флагом `VALID`, а `pipeline_cache_hits` учитывает среди них только ответы с флагом `APPLICATION_PIPELINE_CACHE_HIT`. Драйвер может не предоставить обратную связь. По этим значениям нельзя определить выигрыш во времени кадра.

Команда `pwsh -File tests/rendering/check-pipeline-cache.ps1 -BuildDirectory builds/phase10-review` проверяет повторное создание конвейеров при изменении размеров окна, отдельный отсчёт на новом устройстве и отсутствие ошибок валидации Vulkan.

## Отсечение и группировка экземпляров в Phase 10

При загрузке меша рендерер проверяет геометрию через `serialization::validateMesh` и вычисляет границы по индексированным вершинам. Для каждого экземпляра он переносит шесть плоскостей Vulkan в локальные координаты меша с помощью строк матрицы `clipFromModel`. Отсекается только объём, целиком лежащий снаружи хотя бы одной плоскости с учётом погрешности вычислений. Касание плоскости сохраняет объект. Диапазон глубины до деления на W равен [0, W].

Порядок сцены сохраняется. В основном проходе соседние записи одного меша с одинаковой заменой материала и одинаковым доступным уровнем детализации образуют группу. Пропуск записи разрывает группу. Для каждого примитива группы записывается один `drawIndexed`. Матрицы передаются через привязку 1 с шагом `sizeof(SolidTransform)`. Страница вмещает 512 экземпляров. Граница страницы всегда начинает новую группу.

Рендерер владеет страницами до завершения всех записанных команд. Загрузка и чтение вершин идут в порядке подачи на одной графической очереди. Перед перезаписью буфера барьер упорядочивает предыдущее чтение и запись, после копирования делает данные доступными на этапе vertex input. Временные CPU-массивы можно освободить после записи `vkCmdUpdateBuffer`.

Перегрузка `record` с матрицей возвращает `SolidDrawStats` для геометрии основного прохода. Диагностика Sandbox показывает последний кадр. Счётчик треугольников учитывает число экземпляров и выбранные диапазоны индексов. Дополнительные проходы, эффекты, отладочные линии и постобработка исключены. Эти числа не измеряют время GPU и количество видимых пикселей.

Проверка на Windows с Vulkan и Forge из одной сборки

```powershell
pwsh -File tests/rendering/check-instancing.ps1 -BuildDirectory builds/phase10-review
```

Три группы материалов на 1 025 кубах пересекают две границы страниц. Ожидаются 5 команд, 12 300 треугольников и ноль ошибок Vulkan за 120 кадров. Исходная сцена, пакет и журнал сохраняются в `temp/phase10/`.

## Воспроизведение исправления QtBase

Для эксперимента подготовлен [патч барьера acquire](../patches/qtbase-6.12.1-swapchain-acquire.patch) к QtBase 6.12.1, commit `5af1a37e31a869cd6eb8a73d82e2c71a450e6634`. SHA-256 официального архива модуля `cd837bb9fd631e20439a04eaa0c2f252f19ad92fdf5adf10229d0fbc2fab2d53`. `git apply --check` подтвердил применимость. Патч ставит source stage перехода на стадию `COLOR_ATTACHMENT_OUTPUT`, на которой Qt ждёт семафор получения изображения. [Исходные архивы Qt 6.12.1](https://download.qt.io/official_releases/qt/6.12/6.12.1/submodules/)

Изолированный QRhi-прогон загрузил собранную с патчем `Qt6Gui.dll` и завершил пять пустых кадров и пять кадров с проходом очистки. Оба прогона на втором мониторе прошли синхронизационную валидацию. Путь загруженной библиотеки и результаты сохранены в `build/qt-rhi-investigation/rhi-patched-empty.log` и `rhi-patched-pass.log`.

Для воспроизведения скачайте исходные архивы `qtbase`, `qtshadertools`, `qtsvg` и `qtdeclarative` в формате `*-everywhere-src-6.12.1.tar.xz` в один каталог. Из x64 MSVC Developer PowerShell укажите Vulkan SDK и запустите сценарий. Нужны PowerShell 7.3+, Git, CMake, Ninja и RTK.

```powershell
$env:VULKAN_SDK = 'C:\VulkanSDK\1.4.363.1'
pwsh -File tools/build-phase1-qt.ps1 -ArchiveDirectory temp/qt-archives
```

Сценарий сверяет SHA-256 всех четырёх архивов, применяет патч к QtBase и устанавливает модули Release в `builds/q/sdk`. Для длинного пути репозитория укажите короткий выделенный каталог внутри `builds/` через `-WorkDirectory`. Имена генерируемых объектов Qt Quick могут превысить предел длины пути MSVC.

```powershell
$qt = (Resolve-Path builds/q/sdk).Path
cmake --preset windows-dev -B builds/studio-phase1 -DKINETIK_VULKAN_SPIKE=ON -DKINETIK_STUDIO_SPIKE=ON "-DCMAKE_PREFIX_PATH=$qt"
rtk err cmake --build builds/studio-phase1 --target kinetik-studio-spike
$env:PATH = "$qt/bin;$env:VULKAN_SDK/Bin;$env:PATH"
$env:VK_LAYER_VALIDATE_SYNC = '1'
$env:VK_LOADER_LAYERS_DISABLE = '~implicit~'
foreach ($scale in '1', '1.5') {
    $env:QT_SCALE_FACTOR = $scale
    ./builds/studio-phase1/apps/studio/kinetik-studio-spike.exe --exercise
    if ($LASTEXITCODE -ne 0) { throw "Studio validation failed at scale $scale" }
}
```

Studio загрузила `Qt6Core.dll`, `Qt6Gui.dll`, `Qt6Quick.dll` и `Qt6QuickControls2.dll` из этого префикса. На втором мониторе DELL S2240L оба прогона при 1× и 1,5× подтвердили ввод и пересоздание окна и завершились с `validation_errors=0`. Пути DLL, вывод приложения и тайминги сохранены в `build/qt-rhi-investigation/studio-patched-installed-*.log`.

Сценарий сборки повторно проверен на чистом рабочем каталоге. Новый SDK прошёл QRhi-прогоны по пять пустых кадров и кадров с очисткой, а также `Studio --exercise` при 1× и 1,5× на втором мониторе. В обоих прогонах Studio загрузила все четыре библиотеки из нового SDK и сообщила `validation_errors=0`. Журналы Studio сохранены в `temp/phase1-qt/studio-rebuilt-qt-*.log`.
