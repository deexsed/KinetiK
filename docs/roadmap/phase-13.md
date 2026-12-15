# Phase 13. Аккаунты, экономика и прогрессия

Аккаунт, магазин и комплект доступны через HTTPS/JSON и консольный клиент Linux. На полигоне оператор связывает игроков с местами в составе Studio. Графический экран магазина, реальные платежи, автоматический подбор игроков и регистрация экземпляров сервера не входят в этот сценарий. См. [решение по архитектуре](../adr/0041-account-economy.md).

## Сборка

Для Linux x64 нужны зависимости [доставки результатов](../adr/0038-result-delivery.md#сборка-и-запуск), libcurl 8.14.1 и [ICU 76.1](../../backend/accounts/README.md). В сборке Backend нет Physics, Vulkan, Qt и SDL. Для полноценного матча нужна также сборка Dedicated Server с GameNetworkingSockets.

```sh
cmake --preset linux-backend-release
cmake --build --preset linux-backend-release
ctest --preset linux-backend-release
cmake --preset linux-server-release -B builds/delivery -DKINETIK_RESULT_SENDER=ON -DKINETIK_NETWORK_RUNTIME=ON
cmake --build builds/delivery --target kinetik-result-sender kinetik-game-server kinetik-bot
```

## Инициализация PostgreSQL

Укажите отдельную БД через переменные libpq. Используйте приватный локальный сокет или проверяемое TLS-соединение. Владелец схемы и три роли LOGIN без административных прав должны быть разными. Ниже предполагаются уже созданные роли `kinetik_api`, `kinetik_launcher` и `kinetik_receiver`. Применяйте каждую миграцию один раз. Если 001 уже применена, начинайте с 002.

```sh
psql -X -v ON_ERROR_STOP=1 -f backend/results/001_match_results.sql \
  -f backend/economy/002_accounts.sql -f backend/economy/003_rewards.sql \
  -f backend/economy/004_store.sql -f backend/accounts/005_auth.sql \
  -f backend/economy/006_matches.sql -f backend/economy/007_matchmaking.sql
psql -X -v ON_ERROR_STOP=1 -v api=kinetik_api -v operator=kinetik_launcher \
  -v receiver=kinetik_receiver -f backend/economy/grants.sql
```

## API аккаунтов

В отдельном терминале выполните `PGUSER=kinetik_api builds/linux-backend-release/backend/kinetik-game-backend 127.0.0.1 19443 --accounts server.pem server.key`. Запускайте внутренний приёмник на другом порту согласно [ADR 0038](../adr/0038-result-delivery.md).

Клиент `builds/linux-backend-release/backend/account/kinetik-account-client <https-origin> <ca.pem> <action> [token-file]` принимает один объект JSON через stdin. Он выполняет POST на `/v1/<action>`. Токен передаётся в заголовке Authorization по схеме Bearer. Лимит запроса — 4 КиБ, ответа — 256 КиБ. Для одного адреса действует окно в минуту на 180 запросов, в том числе максимум 12 регистраций и входов. Устанавливайте `umask 077`. Не выводите ответы с секретами в терминал или журнал.

| Действие | Поля JSON | Результат |
| --- | --- | --- |
| `signup`, `signin` | `nickname`, `password` | `token` для сессии. Файл токена содержит только 64 строчных hex-символа, права 0600 |
| `profile` | `{}` | Имя, XP, звание, порог следующего звания, история наград, кошелёк, последние 30 проводок и магазин |
| `buy` | `offer`, `key` | Заказ и остаток |
| `equip` | `item`, `drive`, `key` | Выбранный облик для `tracked` или `wheeled` |
| `unequip` | `slot`, `drive`, `key` | Снятие `paint` или `trail` |
| `consume` | `item`, `key` | Расход одной единицы |
| `ticket` | `{}` | `ticketId` для оператора и приватный `secret` для входа в матч |
| `signout` | `{}` | Отзыв сессии и неиспользованного билета |

Для каждой новой операции магазина генерируйте UUID `key` в нижнем регистре. После потери ответа повторите запрос с тем же ключом. Проверяйте поле `ok` в квитанциях. При отказе магазин возвращает `reason`, для условий доступности также `reasons`. Код HTTP 400 означает ошибку данных или авторизации, 429 — превышение частоты, 503 — недоступность обработки.

## От покупки до игры

1. Получите профиль. В `shop.items` проверьте состояния `locked`, `available`, `owned`, `equipped`. После повышения до второго звания при 10 XP доступна покупка `paint.cobalt` за 100 Credits. Предложение `bundle.cobalt` за 125 Credits также включает `trail.spark`. Укажите идентификатор предложения в `buy`, затем идентификатор предмета и ходовую в `equip`.
2. Каждый игрок получает новый билет. Сохраните секрет как 64 строчных hex-символа в приватный файл. Разрешён завершающий LF. Подготовьте операторский JSON с полями `lineup` (объект [состава Studio](../../tests/vehicle/fleet.lineup.json)) и `players` (по одной записи с полями `ticketId`, `seat`, `entity` на каждую машину). Номер места равен индексу сущности карты плюс один.
3. Передайте этот объект через stdin в `PGUSER=kinetik_launcher builds/linux-backend-release/backend/kinetik-game-backend --prepare`. Сохраните из ответа только `lineup` в общий файл состава и отдельно `admission` в закрытый серверный файл. Не передавайте весь ответ игрокам.
4. Запустите сервер TDM с `--lineup <общий файл> --admission <закрытый файл>`. Участнику в Sandbox нужны `--connect <ip:port> --vehicle <место> --lineup <общий файл> --ticket <файл секрета>`. Бот использует `kinetik-bot <client.kpak> <ip:port> <место> --lineup <общий файл> --ticket <файл секрета>`.
5. Отправьте сохранённый итог через `kinetik-result-sender`. Повторно запросите профиль. Начисление происходит при фиксации результата в PostgreSQL. Матчи без зарегистрированных мест не оплачиваются.

Первая ревизия содержит 30 званий. Награждаются первые 20 матчей в сутки UTC с уроном либо победой. Базовая награда — 100 Credits и 10 XP. За каждую из первых пяти выведенных из строя машин соперника начисляется 5 XP. Каждые 25 единиц урона дают 1 XP, максимум 20 XP. Победа команды добавляет 10 XP. Каждая новая ступень даёт ещё 25 Credits, умноженные на номер ступени. Баланс тестовый. Из валют включены только Credits.

## Воспроизводимая проверка

На одноразовой БД после миграций запустите проверки владельцем схемы. Сетевой тест оставляет в БД тестовые аккаунты и результаты. Для него нужен каталог с `linux-server.kpak` и `windows-client.kpak` от `build-btr-fleet.ps1 -Duel` из [Phase 12](phase-12.md). Задайте его абсолютный путь в `PACKAGE`. Нужны Python 3.13, OpenSSL и права на локальное подключение под тремя ролями.

```sh
psql -X -v ON_ERROR_STOP=1 -v api=kinetik_api -v operator=kinetik_launcher -v receiver=kinetik_receiver \
  -f tests/economy/permissions.sql -f tests/economy/ledger.sql \
  -f tests/economy/rewards.sql -f tests/economy/store.sql
builds/linux-backend-release/backend/accounts/kinetik-account-tests --database
root="$PWD"
b="$root/builds/linux-backend-release/backend"
d="$root/builds/delivery"
mkdir -p temp/phase13
cd "$(mktemp -d "$root/temp/phase13/check-XXXXXX")"
sh "$root/tests/economy/test-certificates.sh" certs
PGUSER=kinetik_launcher python3 -B "$root/tests/economy/check_match.py" \
  "$b/kinetik-game-backend" "$b/account/kinetik-account-client" \
  "$d/apps/server/kinetik-result-sender" "$d/apps/server/kinetik-game-server" \
  "$d/game/bots/kinetik-bot" "$PACKAGE" certs/ca.pem certs/server.pem certs/server.key \
  certs/client.pem certs/client.key --api kinetik_api --receiver kinetik_receiver
```

Проверка включает два матча, отказ при чужом билете, повторную отправку результата, четыре одновременных повтора покупки и применение приобретённого облика во втором матче.
