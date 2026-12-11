# ADR 0004 · Общий Vulkan Renderer для Sandbox и Studio

**Статус** Принято для Phase 1 на RTX 3090 Ti. Studio подтверждена с исправлением QtBase 6.12.1, описанным ниже.

Минимальный профиль Windows Phase 1 включает Vulkan 1.3, очередь graphics/present, `VK_KHR_swapchain`, поддержку 4× MSAA для выбранного цветового attachment и ненулевое число valid timestamp bits для GPU-замеров. Sandbox создаёт instance и устройство, запрашивая только этот базовый профиль. Для Studio проверен `R8G8B8A8_UNORM` с отдельным однообразцовым изображением, доступным как sampled image. DXC и SPIRV-Tools используют `vulkan1.3`. Проверенный профиль конкретного GPU и версии инструментов приведены в [Phase 1](../roadmap/phase-1.md).

Renderer заимствует физическое и логическое устройство и записывает одну и ту же отрисовку в любом подходящем command buffer. Два прохода используют 4× MSAA с аппаратным resolve в однообразцовое изображение. SDL3 выделяет swapchain и использует финальный layout `PRESENT_SRC_KHR`. Qt Quick владеет устройством, очередью, основным command buffer и swapchain. На потоке scene graph viewport выделяет своё offscreen-изображение и отдаёт его QML как не владеющую Vulkan-изображением текстуру с финальным layout `SHADER_READ_ONLY_OPTIMAL`. Рендеринг viewport и композиция идут в одном command buffer до и во время основного прохода Qt Quick. Перед записью вне Qt QML рендера используется `beginExternalCommands`, затем запрашивается текущий command buffer.

Перед перезаписью изображения зависимость render pass упорядочивает предыдущее чтение текстуры в fragment stage и предыдущие операции color attachment. Перед выборкой нового содержимого цветовые записи видимы fragment stage. GPU timestamp queries привязаны к frame slot Qt Quick. Приложения удерживают Vulkan-объекты до завершения команд. В прототипе пересоздание целей и выход используют `vkDeviceWaitIdle`. Стоимость ожидания требует отдельной оценки перед переносом в рабочий редактор.

Трассы `VK_LAYER_LUNARG_api_dump` из Vulkan SDK 1.4.363.1 на RTX 3090 Ti подтверждают путь композиции. Для каждого записанного offscreen-изображения attachment рендерера и `COMBINED_IMAGE_SAMPLER` Qt Quick ссылаются через свои `VkImageView` на один `VkImage`. Память изображений имеет только `DEVICE_LOCAL` и не отображается в адресное пространство CPU. В записанных вызовах нет `vkCmdCopyImageToBuffer` и `vkCopyImageToMemory`. В первом кадре оба render pass записаны в один command buffer.

Трасса `build/phase1-studio-api-path.vulkan.log` содержит три показа кадра и заканчивается по тайм-ауту после вывода `validation_errors`. Ограниченная трасса `build/phase1-studio-api-path-limited.vulkan.log` содержит два показа и доходит до `vkDestroyInstance`. В этом прогоне вызов сценария ввода завершился ошибкой. Для приёмки ввода и жизненного цикла используются отдельные прогоны с синхронизационной валидацией без API dump.

Qt 6.12.0 воспроизводит `VUID-VkImageCreateInfo-initialLayout-12478` на чистом QML с Controls. Qt 6.12.1 меняет исходный layout оптимально размещённых текстур на `UNDEFINED`. Отдельный воспроизводимый sync hazard в Qt QRhi относится к переходу swapchain-изображения из `UNDEFINED` в `PRESENT_SRC_KHR` при пустом кадре. Он остаётся в официальной 6.12.1. Диагностика работает с включённой синхронизационной валидацией. [Исходник Qt 6.12.1](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qrhivulkan.cpp)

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
