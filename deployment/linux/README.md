# Эксплуатация закрытой альфы

Подготовьте Linux x64 с systemd, PostgreSQL 17, Python 3.11+ и зависимостями из [сборки аккаунтов](../../docs/roadmap/phase-13.md). Установите миграции 001–007 и права отдельных ролей. Для существующей БД см. [переход с 006](database.md). Не давайте процессам права владельца схемы.

## Конфигурация узла

Создайте непривилегированных пользователей kinetik-accounts, kinetik-results и kinetik-slot. Используйте файлы /etc/kinetik/{accounts,results,slot}.env под управлением администратора. Для каждого задайте PGDATABASE, PGUSER, PGHOST и при необходимости PGPASSFILE с доступом только соответствующей роли. Для удалённого PostgreSQL включите PGSSLMODE=verify-full и PGSSLROOTCERT. Роли соответственно api, receiver и launcher. Для двух API дополнительно укажите BIND, PORT, CERT, KEY и MODE. Значение MODE для accounts равно --accounts, для results это абсолютный путь CA клиентов mTLS. Откройте извне только HTTPS аккаунтов и UDP игровых слотов. Закрытый ключ отправителя выдавайте только kinetik-slot. Храните секреты за пределами каталога релизов.

Пример /etc/kinetik/depot1.json. Подставьте опубликованные адреса и хеши из доверенной сборки карты. Получить объект sha256 можно через `python3 -IB deployment/linux/host.py --pins /srv/kinetik/depot`. Каталог карты доступен службам только для чтения. Имя слота определяет его StateDirectory.

```json
{
  "version": 1,
  "state": "/var/lib/kinetik-depot1",
  "mapRoot": "/srv/kinetik/depot",
  "sha256": {"map.json":"…","lineup.json":"…","linux-server.kpak":"…"},
  "server": "/opt/kinetik/current/kinetik-game-server",
  "backend": "/opt/kinetik/current/kinetik-game-backend",
  "sender": "/opt/kinetik/current/kinetik-result-sender",
  "listen": "0.0.0.0:29455",
  "endpoint": "192.0.2.10:29455",
  "tdm": "300,30,3",
  "resultOrigin": "https://localhost:29454",
  "ca": "/etc/kinetik/ca.pem",
  "certificate": "/etc/kinetik/slot.pem",
  "key": "/etc/kinetik/slot.key"
}
```

## Выкладка

Нужны GNU coreutils, findutils, cmp и flock. Дерево релизов принадлежит администратору, у служб нет прав на запись. Подготовка публикует версию целиком после проверки и отказывается заменять уже существующую. После ошибки копирования можно повторить stage с тем же номером. Команда verify проверяет состав, исполняемые файлы и SHA-256 без остановки служб. При активации проверка повторяется под блокировкой.

Для автономной проверки выполните `sh tests/alpha/check_deploy.sh temp/phase14 SERVER BACKEND SENDER` с существующим временным каталогом и тремя путями к бинарникам из примера ниже. Тест работает в отдельном подкаталоге без обращения к systemd.

Запускайте от администратора из проверенного дерева исходников. Для второй карты заведите независимый слот terrasses1 с отдельным портом и состоянием. В activate перечислите **все** слоты хоста. Обновляйте по одному узлу. Скрипт [drain.sh](drain.sh) предварительно проверяет конфигурации и состояния всех указанных слотов. Если systemd сообщает об активном, сбойном или ожидающем выполнения задания слоте за пределами списка остановки, скрипт завершится до остановки любой службы. Он передаёт работающие службы одной команде `systemctl stop`, чтобы остальные слоты прекращали подбор уже во время завершения первого матча. Неактивные слоты пропускаются. Переключение версии требует успешного завершения каждой остановленной службы и пустого повторного списка слотов в systemd. До конца активации исключите параллельный запуск слотов вручную или сторонней автоматизацией. Блокировка скрипта действует только между вызовами `activate`. При ошибке проверьте журнал, очередь и доставку до повторной попытки.

```sh
sh deployment/linux/deploy.sh stage /opt/kinetik 0.15.0-alpha.6 \
  builds/delivery/apps/server/kinetik-game-server \
  builds/linux-backend-release/backend/kinetik-game-backend \
  builds/delivery/apps/server/kinetik-result-sender
sh deployment/linux/deploy.sh verify /opt/kinetik 0.15.0-alpha.6
sh deployment/linux/deploy.sh activate /opt/kinetik 0.15.0-alpha.6 depot1 terrasses1
systemctl enable kinetik-service@accounts kinetik-service@results kinetik-slot@depot1 kinetik-slot@terrasses1
systemctl is-active kinetik-service@accounts kinetik-service@results
python3 -IB /opt/kinetik/current/host.py --health /etc/kinetik/depot1.json
journalctl -u kinetik-slot@depot1 --since '15 minutes ago'
```

В первые 60 секунд после назначения слот запускает сервер (`starting`) и ждёт подключения игроков после открытия UDP (`assembling`). Если к сроку состав не собрался, слот пишет `assembly_timeout=1`, завершает процесс, закрывает назначение и снова принимает очередь. Счётчик `completed` при этом не растёт. После сигнала старта (`running`) действует лимит длительности матча плюс 90 секунд. Таймаут запуска, превышение этого лимита и аварийный выход сервера переводят слот в `failed` с ненулевым кодом для перезапуска через systemd.

`--health` возвращает ненулевой код для `failed`, `stopped`, неизвестной фазы и метки времени из будущего или возрастом от 55 секунд. Для изолированной проверки на Linux из корня проекта выполните `mkdir -p temp/phase14/slot-test && (cd temp/phase14/slot-test && python3 -B ../../../tests/alpha/check_slot.py -v)`. Тест использует локальные дочерние процессы и управляемые часы без подключения к БД.

После обновления проверьте авторизацию и матч с тестовыми аккаунтами. Ошибки запуска, устаревший health.json, рост очереди и отсутствие подтверждения требуют проверки журнала. Запускайте `psql -X -f deployment/linux/monitor.sql` от роли launcher каждые сутки для удаления отчётов старше 14 дней и просроченных билетов. Для отката повторите activate с предыдущим номером, когда версия совместима с текущими контрактами и схемой. Не перезаписывайте SQLite или PostgreSQL при откате бинарников. Манифест в releases проверяет сохранность уже доверенной локальной копии. Он не удостоверяет поставщика.

В отчёте `monitor.sql` очереди и экземпляры разделены по карте, ревизии и протоколу. Счётчик `waiting` учитывает билеты с активностью за последние 15 секунд и остатком срока действия более 5 секунд. Он показывает размер очереди без учёта кратковременных блокировок при назначении. Проверка на отдельной пустой тестовой БД со схемой 007 и правами служб выполняется из корня через `PGDATABASE=kinetik_monitor_test PGUSER=kinetik_owner bash tests/alpha/check_monitor.sh kinetik_launcher`. Пример создаёт тестовые строки. Повтор требует новой пустой БД.
