# ADR 0004 · Общий Vulkan Renderer для Sandbox и Studio

**Статус** Sandbox подтверждён на RTX 3090 Ti. Приёмка Studio и общих требований жизненного цикла зависит от результата синхронизационной валидации Qt Quick.

Sandbox создаёт Vulkan instance и устройство с одной очередью graphics/present. Целевой API прототипа Vulkan 1.3, обязательное расширение устройства `VK_KHR_swapchain`. GPU-замеры требуют ненулевого числа valid timestamp bits. Дополнительные features устройства Sandbox не запрашивает. Проверенный профиль конкретного GPU и версии инструментов приведены в [Phase 1](../roadmap/phase-1.md).

Renderer заимствует физическое и логическое устройство и записывает одну и ту же отрисовку в любом подходящем command buffer. Два прохода используют 4× MSAA с аппаратным resolve в однообразцовое изображение. SDL3 выделяет swapchain и использует финальный layout `PRESENT_SRC_KHR`. Qt Quick владеет устройством, очередью, основным command buffer и swapchain. На потоке scene graph viewport выделяет своё offscreen-изображение и отдаёт его QML как не владеющую Vulkan-изображением текстуру с финальным layout `SHADER_READ_ONLY_OPTIMAL`. Рендеринг viewport и композиция идут в одном command buffer до и во время основного прохода Qt Quick. Перед записью вне Qt QML рендера используется `beginExternalCommands`, затем запрашивается текущий command buffer.

Перед перезаписью изображения зависимость render pass упорядочивает предыдущее чтение текстуры в fragment stage и предыдущие операции color attachment. Перед выборкой нового содержимого цветовые записи видимы fragment stage. GPU timestamp queries привязаны к frame slot Qt Quick. Приложения удерживают Vulkan-объекты до завершения команд. В прототипе пересоздание целей и выход используют `vkDeviceWaitIdle`. Стоимость ожидания требует отдельной оценки перед переносом в рабочий редактор.

Трассы `VK_LAYER_LUNARG_api_dump` из Vulkan SDK 1.4.363.1 на RTX 3090 Ti подтверждают путь композиции. Для каждого записанного offscreen-изображения attachment рендерера и `COMBINED_IMAGE_SAMPLER` Qt Quick ссылаются через свои `VkImageView` на один `VkImage`. Память изображений имеет только `DEVICE_LOCAL` и не отображается в адресное пространство CPU. В записанных вызовах нет `vkCmdCopyImageToBuffer` и `vkCopyImageToMemory`. В первом кадре оба render pass записаны в один command buffer.

Трасса `build/phase1-studio-api-path.vulkan.log` содержит три показа кадра и заканчивается по тайм-ауту после вывода `validation_errors`. Ограниченная трасса `build/phase1-studio-api-path-limited.vulkan.log` содержит два показа и доходит до `vkDestroyInstance`. В этом прогоне вызов сценария ввода завершился ошибкой. Для приёмки ввода и жизненного цикла используются отдельные прогоны с синхронизационной валидацией без API dump.

Qt 6.12.0 воспроизводит `VUID-VkImageCreateInfo-initialLayout-12478` на чистом QML с Controls. Qt 6.12.1 меняет исходный layout оптимально размещённых текстур на `UNDEFINED`. Отдельный воспроизводимый sync hazard в Qt QRhi относится к переходу swapchain-изображения из `UNDEFINED` в `PRESENT_SRC_KHR` при пустом кадре. Он остаётся в официальной 6.12.1. Диагностика работает с включённой синхронизационной валидацией. [Исходник Qt 6.12.1](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qrhivulkan.cpp)

## Воспроизведение исправления QtBase

Для эксперимента подготовлен [патч барьера acquire](../patches/qtbase-6.12.1-swapchain-acquire.patch) к QtBase 6.12.1, commit `5af1a37e31a869cd6eb8a73d82e2c71a450e6634`. SHA-256 официального архива модуля `cd837bb9fd631e20439a04eaa0c2f252f19ad92fdf5adf10229d0fbc2fab2d53`. `git apply --check` подтвердил применимость. Патч ставит source stage перехода на стадию `COLOR_ATTACHMENT_OUTPUT`, на которой Qt ждёт семафор получения изображения. [Исходные архивы Qt 6.12.1](https://download.qt.io/official_releases/qt/6.12/6.12.1/submodules/)

Изолированный QRhi-прогон загрузил собранную с патчем `Qt6Gui.dll` и завершил пять пустых кадров и пять кадров с проходом очистки. Оба прогона на втором мониторе прошли синхронизационную валидацию. Путь загруженной библиотеки и результаты сохранены в `build/qt-rhi-investigation/rhi-patched-empty.log` и `rhi-patched-pass.log`.

Для проверки окна Studio нужен согласованный локальный SDK QtBase, QtShaderTools и QtDeclarative. Соберите модули в отдельном префиксе, сконфигурируйте KinetiK с этим префиксом и повторите `kinetik-studio-spike --exercise` при `VK_LAYER_VALIDATE_SYNC=1`.
