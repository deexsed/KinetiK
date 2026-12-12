# Changelog

Журнал фиксирует значимые изменения KinetiK. Формат основан на [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), версии следуют [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.7.0] - 2026-12-12

### Added

- Компонент Rigid Body в исходных сценах и prefab с типом движения, массой, трением, упругостью и настройкой непрерывного обнаружения столкновений.
- Play in Editor в отдельном мире с паузой, шагом 1/60 с, перезапуском, просмотром скоростей и возвратом к исходной сцене.
- Инспектор физических тел в Studio и визуализация коллайдеров в Sandbox по F3.

### Changed

- KMAP v4 хранит типы тел, массу, режим CCD и общую таблицу физических материалов в обоих пакетах. Пакеты карты нужно пересобрать.

## [0.6.0] - 2026-12-12

### Added

- Реестр Forge с постоянными UUID и вкладка Assets в Studio.
- Импорт статической геометрии glTF с внешними буферами и трансформациями узлов.
- Предпросмотр glTF во Vulkan viewport Studio и проверка раскладки SPIR-V при сборке.
- Сохранение и размещение иерархий prefab в Studio с Undo/Redo.
- Привязка glTF-мешей к сущностям и prefab по UUID ресурса.
- Редактирование Box Collider в Studio и сохранение коллайдеров в сценах и prefab.
- Сборка клиентского и серверного пакетов карты одной ревизии и загрузка в Windows Sandbox и Linux Server.
- Инкрементальная сборка мешей Forge по содержимому glTF и внешних зависимостей.
- Имена объектов в Studio с сохранением в сценах и prefab.
- Миниатюры glTF в списке Assets и общая тема Studio.
- Текстурные материалы glTF в Studio и Sandbox. Forge компилирует карты base color, metallic-roughness, normal и emissive в KTX2.

### Changed

- KMSH v6 хранит тангенсы, KMAP v2 включает параметры материалов и хеши текстур. Ранее собранные пакеты нужно пересобрать.

### Fixed

- Масштабирование в Studio обновляет геометрию во время жеста и сохраняет противоположную границу.
- Навигация в Hierarchy и выделение мешей во вьюпорте синхронизированы с инспектором.
- Числовые поля инспектора одинаково разбирают и отображают числа в текущей локали.

- Linux CI включает тест кодека KMSH в контекст сборки Docker.

## [0.5.0] - 2026-12-11

### Added

- Phase 4. Studio сохраняет и открывает сцены, редактирует иерархию и трансформации через инспектор и манипуляторы, поддерживает Undo/Redo и хранит настройки рабочей области.

## [0.4.0] - 2026-12-11

### Added

- Phase 3. Общий Vulkan-рендерер с перспективной камерой, глубиной, MSAA, текстурами KTX2, освещением и отладочной геометрией.

## [0.3.0] - 2026-12-11

### Added

- Phase 2. Жизненный цикл сущностей World, локальные трансформации, фиксированный тик, очередь задач и сериализация исходной сцены.

## [0.2.0-preview.1] - 2026-12-11

### Added

- Phase 1. Локальные прототипы Vulkan, Studio, Jolt, переносимых ресурсов, техники и прямого UDP. Внешний UDP-прогон остаётся открытым.

## [0.1.0] - 2026-12-11

### Added

- Phase 0. Основа репозитория, CMake-пресеты, общий Core, Windows Sandbox и Linux headless Server.

[Unreleased]: https://github.com/deexsed/KinetiK/compare/v0.7.0...HEAD
[0.7.0]: https://github.com/deexsed/KinetiK/compare/v0.6.0...v0.7.0
[0.6.0]: https://github.com/deexsed/KinetiK/compare/v0.5.0...v0.6.0
[0.5.0]: https://github.com/deexsed/KinetiK/compare/v0.4.0...v0.5.0
[0.4.0]: https://github.com/deexsed/KinetiK/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/deexsed/KinetiK/compare/v0.2.0-preview.1...v0.3.0
[0.2.0-preview.1]: https://github.com/deexsed/KinetiK/compare/v0.1.0...v0.2.0-preview.1
[0.1.0]: https://github.com/deexsed/KinetiK/tree/v0.1.0
