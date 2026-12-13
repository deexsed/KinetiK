# ADR 0038. Доставка итогов тестовых матчей

Статус — принято для локального полигона Linux x64. Основание — §60 [PLAN.md](../../PLAN.md).

## Контракт

Отдельный процесс читает [очередь SQLite](0037-match-results.md) в порядке записи. Локальный JSON преобразуется в [MatchResult v1](../../contracts/results/match.proto). Поля времени выражены в тиках, UUID занимают 16 байт в сетевом порядке, ревизия занимает 32 байта. Участники упорядочены по месту. Кодек обеих сторон проверяет схему, счёт, часы, состояния участников и баланс нанесённого и полученного урона. Принимается точное представление закреплённого кодека Protobuf. При смене версии нужно проверить эталонные байты и повторную отправку старых записей.

Внутренний маршрут `POST /internal/v1/match-results` требует mTLS, `application/x-protobuf` и единственный Content-Length до 16 КиБ. Сжатие и Transfer-Encoding запрещены. Доверенный оператор задаёт сертификаты и отдельный центр сертификации отправителей. Каждый выданный им клиентский сертификат даёт право отправлять тестовые результаты. Привязка к конкретному экземпляру матча и аккаунтам пока отсутствует. Тестовые места не дают права на награды.

Backend зависит от контракта без игровых и графических модулей. Четыре обработчика обслуживают очередь до 32 ожидающих соединений. В PostgreSQL первичный ключ — UUID матча. Транзакция READ COMMITTED вставляет запись или сравнивает сохранённые байты отдельным запросом после ожидания конкурирующей вставки. Только после COMMIT возвращается 200 и Receipt с UUID и SHA-256 тела. Отличающийся повтор даёт 409 с записью UUID в журнале. Ошибка хранилища даёт 503.

Отправитель проверяет имя узла, цепочку сертификатов, тип и точные байты подтверждения. Перенаправления и прокси отключены. До трёх попыток на запись, до 4 секунд на запрос. Бюджет сетевых попыток за запуск — 60 секунд, предел — 100 записей. При ошибке или остатке очереди процесс завершается с ненулевым кодом. Повторный запуск с тем же файлом продолжает с первой неподтверждённой записи. Постоянный конфликт требует разбора оператором и блокирует следующие записи.

## Сборка и запуск

Проверено на Debian 13 x64 с GCC 14. Нужны CMake, Ninja, pkg-config, [Protobuf](https://github.com/protocolbuffers/protobuf/blob/v21.12/LICENSE) 3.21.12 с protoc, [OpenSSL](https://github.com/openssl/openssl/blob/openssl-3.5.10/LICENSE.txt) 3.x. Backend подключает [cpp-httplib](https://github.com/yhirose/cpp-httplib/blob/v0.18.7/LICENSE) 0.18.7 с TLS и [libpq](https://www.postgresql.org/about/licence/) 17.12. Отправитель использует [libcurl](https://curl.se/docs/copyright.html) 8.14.1 с асинхронным DNS и зависимости Linux Server. Системные пакеты предоставляют заголовки и разделяемые библиотеки. Обе цели включаются явно.

```sh
cmake --preset linux-backend-release
cmake --build --preset linux-backend-release
ctest --preset linux-backend-release
cmake --preset linux-server-release -B builds/delivery -DKINETIK_RESULT_SENDER=ON
cmake --build builds/delivery --target kinetik-result-sender
```

На отдельной тестовой базе владелец схемы однократно выполняет миграцию. Для существующей роли kinetik выдаются только указанные права. Используйте локальный сокет PostgreSQL с ограниченными правами. Доступ задают переменные libpq и защищённый файл паролей.

```sh
psql -X -v ON_ERROR_STOP=1 -f backend/results/001_match_results.sql
psql -X -v ON_ERROR_STOP=1 -c 'GRANT USAGE ON SCHEMA kinetik_results TO kinetik; GRANT SELECT, INSERT ON kinetik_results.match_results TO kinetik;'
export PGUSER=kinetik
builds/linux-backend-release/backend/kinetik-game-backend 127.0.0.1 19444 client-ca.pem server.pem server.key
```

В другом терминале запустите отправитель с существующей очередью. Сертификат сервера для этого примера должен содержать DNS:localhost.

```sh
builds/delivery/apps/server/kinetik-result-sender "$QUEUE" https://localhost:19444 server-ca.pem client.pem client.key
```

## Проверки

Для изолированной проверки нужны Python 3.13, psql, тестовая база с миграцией и правами роли kinetik, очередь с одним итогом и временные сертификаты общего тестового CA с назначениями serverAuth и clientAuth. У серверного сертификата единственный SAN DNS:localhost. Обе проверки работают с копиями SQLite. Вторая запускает Backend на loopback и оставляет в тестовой базе одну запись со случайным UUID.

```sh
set -- builds/delivery/apps/server/kinetik-result-sender "$QUEUE" ca.pem server.pem server.key client.pem client.key
python3 -B tests/results/check_delivery.py "$@"
PGUSER=kinetik python3 -B tests/results/check_backend.py "$@" builds/linux-backend-release/backend/kinetik-game-backend
```
