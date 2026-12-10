# Брендинг KinetiK

Знак объединяет наклонную направляющую и шарнир движения, образующие букву K. Один силуэт связывает движок и редактор. На иконке Studio бирюзовая вставка с сеткой помогает отличить редактор от движка в списке приложений.

## Логотипы и иконки приложений

| Материал | Для тёмного фона | Для светлого фона |
| --- | --- | --- |
| KinetiK | [kinetik-dark.svg](kinetik-dark.svg) | [kinetik-light.svg](kinetik-light.svg) |
| KinetiK Studio | [studio-dark.svg](studio-dark.svg) | [studio-light.svg](studio-light.svg) |
| Отдельный знак | [mark-dark.svg](mark-dark.svg) | [mark-light.svg](mark-light.svg) |

Редактируемый мастер [kinetik-identity.vectorcraft](kinetik-identity.vectorcraft) содержит восемь артбордов. В мастере текст сохранён на Segoe UI Semibold. Для интерфейса используйте SVG с буквами в контурах. Сохраняйте охранное поле в 8 единиц при размере артборда знака 64×64.

| Приложение | Ресурс Windows | PNG 256×256 | Вектор |
| --- | --- | --- | --- |
| KinetiK | [kinetik-app.ico](kinetik-app.ico) | [kinetik-app.png](kinetik-app.png) | [kinetik-app.svg](kinetik-app.svg) |
| KinetiK Studio | [studio-app.ico](studio-app.ico) | [studio-app.png](studio-app.png) | [studio-app.svg](studio-app.svg) |

ICO содержат размеры 16, 24, 32, 48, 64, 128 и 256 px. В файле ресурсов Windows используйте `IDI_APP ICON "kinetik-app.ico"` для движка или `IDI_APP ICON "studio-app.ico"` для редактора, указав фактический путь к файлу.

## Палитра

| Цвет | Значение | Применение |
| --- | --- | --- |
| Графит | `#101C2B` | Тёмный фон и знак на светлом фоне |
| Синий панели | `#162940` | Подложка Studio и тёмные панели |
| Светлый текст | `#EBF1F8` | Логотип и надписи на тёмном фоне |
| Бирюзовый | `#55E3D5` | Акцент на тёмном фоне |
| Глубокий бирюзовый | `#08786F` | Акцент на светлом фоне |
| Серо-синий | `#687D95` | Нейтральные пиктограммы интерфейса |

Для панели инструментов используйте [иконки Studio](../studio/icons/README.md). Брендинг задаёт палитру для новых элементов и ресурсов. Подключение к приложению выполняется в целевом модуле.
