# EduTrek backend

Сервер пилота с бейджами EduTrek: пользователи, привязка меток, присутствие на
ресивере, обмен контактами по нажатию, журнал взаимодействий, сглаживание RSSI
и временные ряды.

- HTTP/JSON на C++17 — минимальный сервер на POSIX-сокетах
- SQLite как основное хранилище (вендорная амальгама, без внешних зависимостей)
- Раздача статического фронтенда из `../frontend`
- Серверный рендер HTML-фрагментов для HTMX
- Опциональный кеш присутствия в Redis
- JSONL-журнал всех входящих наблюдений и событий

> В ТЗ упоминался userver. Здесь его нет: на машине не было ни userver, ни
> CMake-инфраструктуры под него. Слои `db`/`signal` не зависят от транспорта,
> поэтому HTTP-слой можно заменить на userver без переписывания логики.

## Сборка

```bash
cd backend
make            # -> bin/edutrek-backend
make test       # C++-тесты сглаживания + smoke-тест API
```

Зависимостей, кроме компилятора, нет: SQLite и nlohmann/json уже лежат в
`third_party/`.

Если GCC в системе не находит `cc1plus`/заголовки libstdc++ (как на машине
разработки), Makefile сам добавляет нужные `-B`/`-I`. Переопределить вручную:

```bash
make TOOLCHAIN="-B/usr/libexec/gcc/x86_64-linux-gnu/15/ -B/usr/lib/gcc/x86_64-linux-gnu/15/"
```

## Запуск

```bash
./bin/edutrek-backend --port 8080 --db edutrek.db --log edutrek.jsonl
```

Фронтенд ищется автоматически: `../frontend`, затем `frontend`, затем `www`.
Каталог можно задать явно через `--www`.

Опции:

| Опция | По умолчанию | Назначение |
|---|---|---|
| `--port N` | `8080` | HTTP-порт |
| `--db PATH` | `edutrek.db` | файл SQLite |
| `--www DIR` | автопоиск | каталог фронтенда (index.html, app.js, …) |
| `--redis HOST:PORT` | выкл. | кеш присутствия (2 с) |
| `--log PATH` | выкл. | JSONL-журнал наблюдений и событий |
| `--rssi1m DB` | `-60` | RSSI на расстоянии 1 м (калибровка) |
| `--path-loss N` | `2.0` | показатель затухания среды |
| `--median N` | `5` | окно медианного фильтра |
| `--ema A` | `0.3` | коэффициент EMA |
| `--kalman-q Q` | `0.5` | шум процесса Калмана |
| `--kalman-r R` | `4.0` | шум измерения Калмана |

Проверка живости: `curl http://127.0.0.1:8080/api/v1/health`.
Сводка: `curl http://127.0.0.1:8080/api/v1/stats`.

## Интерфейс

`/` и `/admin` отдают `frontend/index.html`. HTMX обновляет блоки без
перезагрузки, данные для графиков фронт берёт из `/api/v1`:

- **KPI** — участники, привязанные метки, события, наблюдения (5 с)
- **Присутствие** — карточки людей в зоне: сглаженный RSSI, полоса качества,
  оценка расстояния и время с последнего сигнала (2 с)
- **Сигнал** — SVG-график сглаженного RSSI за 10 минут по выбранной метке
- **Пользователи** — создание, список (10 с)
- **Метки** — привязка и отвязка одной кнопкой
- **Контакты** — автоматически созданные контакты после обмена
- **Взаимодействия** — журнал событий (enter/click/exchange/leave)

Фрагменты рендерит сервер (`src/admin.cpp`), стили и скрипты — в `frontend/`.

## Поток данных

```
бейдж T01 ──BLE──> ресивер S01 ──USB CDC──> tools/receiver_bridge.py ──HTTP──> backend
                                                                        ├─ SQLite
                                                                        ├─ JSONL-журнал
                                                                        └─ Redis (presence)
```

Мост читает строки прошивки ресивера и раскладывает их по API:

```bash
cd backend
# venv прошивки лежит в ../firmware/.venv
env -u APPIMAGE ../firmware/.venv/bin/python tools/receiver_bridge.py \
    --port /dev/ttyACM2 --api http://127.0.0.1:8080

# без железа — прогон готового лога:
python3 tools/receiver_bridge.py --replay ../firmware/stand.log --dry-run
```

Соответствие строк:

| Строка ресивера | Что уходит в API |
|---|---|
| `ENTER,S01,T02,-77,100689` | `observation` + `event kind=enter` |
| `CLICK_SEEN,S01,T02,-79,95624` | `observation` + `event kind=click` |
| `CONTACT_EXCHANGE,T01,T02,95624,S01` | `event kind=exchange` (создаёт контакт) |
| `LEAVE,S01,T02,99273` | `event kind=leave` |
| `READY,...` | игнорируется |

## Структура

```
backend/
  src/main.cpp         CLI, маршруты, автопоиск фронтенда
  src/api.{h,cpp}      REST API v1
  src/admin.{h,cpp}    HTML-фрагменты дашборда (HTMX)
  src/state.{h,cpp}    общее состояние процесса и JSONL-журнал
  src/util.h           json_response, html_escape, fmt1, now_epoch
  src/db.{h,cpp}       SQLite: схема и запросы
  src/http.{h,cpp}     HTTP-сервер, статика, MIME
  src/signal_filter.*  каскад медиана -> EMA -> Калман, расстояние
  src/redis.{h,cpp}    опциональный RESP-клиент (SETEX/GET)
  third_party/         sqlite3, nlohmann/json
  tools/               мост «ресивер -> API»
  tests/               C++-тест фильтров, smoke-тест API
  docs/                API.md, TIMESERIES.md
```

## Что дальше

`docs/TIMESERIES.md` описывает интеграцию временных рядов, логирование и
настройку матмодели на реальных данных: агрегаты по окнам, retention,
калибровка `--rssi1m`/`--path-loss`, метрики качества.
