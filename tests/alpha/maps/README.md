# Карты закрытой альфы

Команды запускаются из корня проекта в PowerShell 7.3+ после сборки Forge, сервера и ботов. Выходной каталог должен быть новым. На подготовку обеих карт используется одна сборка техники.

```powershell
./tests/alpha/maps/build.ps1 -BuildDirectory builds/phase10-client
./tests/alpha/maps/check.ps1 -BuildDirectory builds/phase13-verified
./tests/alpha/maps/check.ps1 -BuildDirectory builds/phase13-verified -ReverseLaunch
```

Для матчей 6×6, 7×7 или 8×8 задайте `-Players 12`, `14` или `16`. Для быстрой проверки с двумя клиентами можно собрать отдельные пакеты с теми же декорациями.

```powershell
./tests/alpha/maps/build.ps1 -Players 2 -OutputDirectory temp/phase14/duel
./tests/alpha/maps/check.ps1 -MapDirectory temp/phase14/duel
```

Ключ `-ReverseLaunch` запускает процессы ботов от последнего места к первому без изменения составов и позиций. Порядок получения пакетов сервером может отличаться от порядка запуска. Для сравнения прогонов сводка содержит флаг запуска и SHA-256 сервера, бота и состава.

Для проверки влияния стартовых полос на 16 местах соберите две версии из одной нейтральной сцены. Ключ `-SwapLanes` меняет соседние пары полос местами по X. Идентификаторы мест и профили сохраняются, обе машины пары по-прежнему стоят напротив друг друга. Для дуэли, 12, 14 и 32 мест этот режим недоступен.

```powershell
$build = 'builds/phase13-verified'
$fleet = ./tests/vehicle/build-btr-fleet.ps1 -BuildDirectory $build -PackageDirectory temp/phase14/lane-fleet -PassThru
$inputs = @{ BuildDirectory=$build; FleetSource=$fleet.FleetSource; FleetBindings=$fleet.FleetBindings }
./tests/alpha/maps/build.ps1 @inputs -OutputDirectory temp/phase14/lane-control
./tests/alpha/maps/build.ps1 @inputs -OutputDirectory temp/phase14/lane-swapped -SwapLanes
foreach ($folder in 'lane-control','lane-swapped') {
    ./tests/alpha/maps/check.ps1 -BuildDirectory $build -MapDirectory "temp/phase14/$folder"
}
```

Сравнивайте одинаковые профили на обеих версиях одной карты. Ревизия карты меняется, поэтому для каждого матча нужны серверный и клиентский архивы из одного каталога. Не публикуйте экспериментальную версию вместо основной.

По умолчанию сборщик создаёт в `temp/phase14/maps/` два каталога.

| Каталог | Карта | Маршруты |
|---|---|---|
| `depot` | Грузовое депо | Восемь ворот под ангарами, обходы между складами и цистернами. |
| `terrasses` | Стальной карнавал · Террасы Парижа | Исходная сцена [Steel Carnival 1889](../../../assets/btr/map/steel-carnival-1889/) с 75 секциями и восемью дополнительными стеклянными преградами. |

Команды стартуют попарно на одинаковом расстоянии от проходов, на Z = ±15 м в депо и ±12 м на террасах. Нечётные места занимают первую сторону, чётные вторую. На каждой полосе совпадают ходовая и игровой профиль, кроме дуэли, где проверяются оба типа техники одновременно. Первые сетевые ID принадлежат машинам, следующие восемь — секциям в порядке возрастания X.

Сервер получает `linux-server.kpak`, клиент — `windows-client.kpak` и `vehicle-parts.txt`. Обоим нужен один и тот же `lineup.json`. В `map.json` записаны UUID карты, её ревизия Forge, название, количество мест и секций. Не смешивайте файлы разных сборок. Для повторного использования нейтральной техники передайте `-FleetSource` и `-FleetBindings` из результата `tests/vehicle/build-btr-fleet.ps1 -PassThru` без `-Duel`.

Ключ `-Stress32` дополнительно собирает `depot32` с задними рядами на Z = ±23 м. Эту карту использует отдельный нагрузочный сервер на 32 места. В обычную поставку входят две карты на 16 мест.

## Проверка

`check.ps1` проводит на Windows два локальных матча TDM по UDP с архивами обеих платформ. Сверяет ревизию и результат из БД с журналом сервера, проверяет места, составы команд, действия каждого клиента, синхронизацию разрушений и ненулевой урон с обеих сторон. Сводки и журналы находятся в `temp/phase14/map-checks/<карта>/`. Для проверки баланса и удобства маршрутов с игроками нужен отдельный плейтест по §76.
