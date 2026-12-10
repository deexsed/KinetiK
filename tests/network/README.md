# Прямой UDP · Phase 1

Прототип использует GameNetworkingSockets 1.6.1 (BSD-3-Clause), прямой UDP и ту же Jolt-модель гусеничной машины, что и испытание полигона. Версии OpenSSL и Protobuf для vcpkg заданы [baseline](vcpkg.json). ICE отключён. Сессии тестовые и допускают соединение по IP без проверки удостоверения сервера. Схема доверия, билеты и допуск внешних пользователей относятся к отдельной проверке §42.

## Сборка

Включите `KINETIK_NETWORK_SPIKE` вместе с `BUILD_TESTING` и укажите vcpkg toolchain и манифест `tests/network`. Команды выполняются из корня проекта в окружении выбранного компилятора.

```powershell
cmake --preset windows-dev -B build/network-win -DKINETIK_NETWORK_SPIKE=ON "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" "-DVCPKG_MANIFEST_DIR=$PWD/tests/network" -DVCPKG_TARGET_TRIPLET=x64-windows-static-md
rtk err cmake --build build/network-win --target kinetik-network-spike kinetik-network-wire-tests kinetik-forge-collision
rtk test ctest --test-dir build/network-win -R network.wire-format --output-on-failure
& build/network-win/tools/forge/collision/kinetik-forge-collision.exe compile tests/network/course.map.json build/course.kcol
```

```sh
cmake --preset linux-server-release -B build/network-linux -DKINETIK_NETWORK_SPIKE=ON \
  "-DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  "-DVCPKG_MANIFEST_DIR=$PWD/tests/network" -DVCPKG_TARGET_TRIPLET=x64-linux
rtk err cmake --build build/network-linux --target kinetik-network-spike kinetik-network-wire-tests
rtk test ctest --test-dir build/network-linux -R network.wire-format --output-on-failure
ldd build/network-linux/tests/network/kinetik-network-spike
```

## Прогон

Сервер и клиенты читают один артефакт `build/course.kcol`, созданный Windows Forge. Для локального Windows-сервера запустите оба профиля. Для проверки двух параллельных экземпляров запустите два процесса сценария с разными портами.

```powershell
$exe = 'build/network-win/tests/network/kinetik-network-spike.exe'
./tests/network/run-scenario.ps1 -Executable $exe -Collision build/course.kcol -Profile clean -Port 27020
./tests/network/run-scenario.ps1 -Executable $exe -Collision build/course.kcol -Profile lossy -Port 27021 -Seed 9102
```

Для Linux-сервера скопируйте на него исходный артефакт и задайте адрес привязки. На Windows укажите доступный клиентам IPv4-адрес сервера. Сохраните серверный вывод рядом с клиентскими журналами. Для проверки внешнего маршрута сервер должен быть доступен по UDP из другой сети.

```sh
build/network-linux/tests/network/kinetik-network-spike server build/course.kcol 0.0.0.0:27020
```

```powershell
./tests/network/run-scenario.ps1 -Executable $exe -Collision build/course.kcol -Profile clean -RemoteServer '192.0.2.10:27020'
```

Замените `192.0.2.10` адресом тестового сервера. Перезапустите сервер для каждого профиля. Профиль `lossy` передаёт UDP-пакеты через отдельные прокси для водителя и наблюдателя с задержкой 50 мс и вероятностью потери 1% в каждом направлении. `profile.json` сохраняет seed, версию среды, настройки и подсчёт пакетов. Отдельный счётчик `ClientPortUnreachable` фиксирует уведомления Windows UDP о недостижимом порте после отправки клиенту.

## Сигналы приёмки

- Клиенты принимают начальную ревизию, применяют её к коллизии и подтверждают серверу. Водитель предсказывает движение и повторяет ещё не подтверждённые команды после применения снимка.
- До открытия машина выдерживает 30 тиков контакта с барьером при продольной скорости ниже 0,30 м/с. Сервер, водитель и наблюдатель проверяют границу у закрытого барьера. Сервер ждёт подтверждения наблюдения остановки от обоих клиентов. Клиент принимает снимки нового поколения после надёжного изменения состояния.
- Смена состояния подтверждается обоими клиентами в пределах 500 мс. Замер по серверным часам включает путь сообщения обратно и даёт верхнюю границу времени применения. Водитель проезжает за барьер. Наблюдатель пересоединяется и получает открытый проход в начальном состоянии нового сеанса.
- Сервер записывает последний обработанный ввод, число отклонённых дубликатов и команд вне окна, пропуски и задержку тиков. Водитель записывает число коррекций от 1 мм и p95 на свободном участке и при контактах. Критерий для свободного участка — p95 до 0,5 м.
