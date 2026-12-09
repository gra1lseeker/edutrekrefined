# EduTrek API v1

Базовый URL: `http://<host>:<port>/api/v1`. Формат — JSON (`Content-Type:
application/json`), кодировка UTF-8. Все ответы содержат поле `ok`
(`true`/`false`), ошибки — `{"ok": false, "error": "<текст>"}` и
соответствующий HTTP-статус.

Отдельный «API обмена данными» — это `POST /api/v1/observations` (телеметрия
RSSI) и `POST /api/v1/events` (события взаимодействия). Ресивер/мост пишет
только туда; чтение — через `presence`, `series`, `contacts`, `interactions`.

## Здоровье и сводка

### `GET /api/v1/health`

```json
{"ok": true, "service": "edutrek-backend", "version": "1.0"}
```

### `GET /api/v1/stats`

Сводка для дашборда: количество сущностей и время последнего наблюдения.

```json
{"ok": true, "users": 3, "tags": 3, "tags_bound": 2, "contacts": 1,
 "observations": 52, "interactions": 2, "last_observation_ts": 1796567398}
```

`last_observation_ts` — unix-время последнего принятого наблюдения (`0`, если
их ещё не было).

## Телеметрия

### `POST /api/v1/observations`

Одно измерение RSSI. Значение прогоняется через сглаживание, результат
сохраняется вместе с сырым RSSI и оценкой расстояния.

```json
{"tag_id": "T01", "receiver_id": "S01", "rssi": -64, "ts_ms": 1796563642000}
```

- `tag_id`, `receiver_id` — обязательны, непустые строки;
- `rssi` — обязательное целое, диапазон `-127..20`;
- `ts_ms` — необязательное время измерения (мс), по умолчанию «сейчас».

Ответ `200`:

```json
{"ok": true, "tag_id": "T01", "receiver_id": "S01", "rssi": -64,
 "smoothed": -69.37, "distance_m": 2.94, "samples": 4}
```

USB-мост может дополнить измерение полем
`"filter": {"mode": "median", "smoothed": -69.37, "samples": 4}`.
В таком запросе `rssi` остаётся исходным, а бэкенд использует переданный
`smoothed` сразу при записи, расчёте расстояния и обновлении `/signal`.
Допустимые режимы — `mean`, `median`, `ema`, `hampel-ema` и `kalman`.
Без поля `filter` работает прежний серверный каскад. При переходе обратно на
серверную обработку фильтр пары запускается с нового отсчёта.

Ошибки: `400` — нет `tag_id`/`receiver_id`, нет `rssi`, `rssi` вне диапазона
или неверный `filter` либо JSON.

### `GET /api/v1/signal?tag_id=T01&receiver_id=S01`

Текущее состояние фильтра по паре (без записи в БД).

```json
{"ok": true, "tag_id": "T01", "receiver_id": "S01",
 "samples": 8, "smoothed": -66.26, "distance_m": 2.06}
```

Если наблюдений ещё не было: `{"ok": true, "samples": 0, "smoothed": null}`.

## Взаимодействия

### `POST /api/v1/events`

Событие от ресивера. `kind=exchange` дополнительно создаёт контакт между
пользователями, если обе метки привязаны к разным пользователям.

```json
{"kind": "exchange", "tag_a": "T01", "tag_b": "T02",
 "receiver_id": "S01", "rssi_a": -58, "rssi_b": -64}
```

- `kind`, `tag_a` — обязательны;
- `tag_b`, `receiver_id` — для парных событий;
- `rssi_a`, `rssi_b` — необязательные целые.

Ответ `200`:

```json
{"ok": true, "kind": "exchange", "contact_created": true}
```

`contact_created` равен `false`, если контакт уже был (пара уникальна) или
метки не привязаны. Рекомендуемые значения `kind`: `enter`, `click`,
`exchange`, `leave`. Любое другое значение просто пишется в журнал.

### `GET /api/v1/contacts`

```json
{"ok": true, "items": [
  {"id": 1, "user_a": 1, "name_a": "Алиса", "user_b": 2, "name_b": "Боб",
   "created_at": "2026-12-06 13:28:37"}
]}
```

### `GET /api/v1/interactions?limit=50`

Журнал событий, новые сверху. `limit` — `1..500`, по умолчанию `50`.

```json
{"ok": true, "items": [
  {"id": 5, "kind": "exchange", "tag_a": "T01", "tag_b": "T02",
   "receiver_id": "S01", "rssi_a": -58, "rssi_b": -64,
   "created_at": "2026-12-06 13:28:37"}
]}
```

`rssi_a`/`rssi_b` присутствуют, только если были переданы.

## Пользователи и метки

### `POST /api/v1/users`

```json
{"name": "Алиса", "email": "alice@example.org"}
```

`name` обязателен; `email` уникален. Ответ `201`: `{"ok": true, "id": 1}`.
Ошибки: `400` — нет имени, `409` — email занят.

### `GET /api/v1/users`

```json
{"ok": true, "items": [
  {"id": 1, "name": "Алиса", "email": "alice@example.org",
   "created_at": "2026-12-06 13:28:37"}
]}
```

### `GET /api/v1/tags`

```json
{"ok": true, "items": [
  {"tag_id": "T01", "label": "бейдж", "user_id": 1, "user_name": "Алиса"}
]}
```

У непривязанной метки поля `user_id` нет, `user_name` пустая строка.

## Присутствие

### `GET /api/v1/presence?ttl=10`

Последнее наблюдение по каждой паре метка-ресивер, не старше `ttl` секунд
(`1..3600`, по умолчанию `10`). При включённом Redis ответ кешируется на 2 с.

```json
{"ok": true, "ttl_s": 10, "items": [
  {"tag_id": "T01", "receiver_id": "S01", "user": "Алиса",
   "rssi": -58, "smoothed": -68.74, "distance_m": 2.73, "seen_ago_s": 0}
]}
```

## Временные ряды

### `GET /api/v1/series?tag_id=T01&bucket_s=10&window_s=300&limit=240`

Агрегаты наблюдений по бакетам фиксированной ширины, в хронологическом
порядке (старые → новые).

Параметры: `tag_id`/`receiver_id` — необязательные фильтры, `bucket_s`
(`1..3600`, по умолчанию `10`), `window_s` (`1..86400`, по умолчанию `300`),
`limit` (`1..2000`, по умолчанию `240`).

```json
{"ok": true, "bucket_s": 10, "window_s": 300, "items": [
  {"t_ms": 1796563870000, "samples": 5, "rssi_avg": -62.0,
   "smoothed_avg": -69.16, "distance_m_avg": 2.88}
]}
```

### `GET /api/v1/observations?tag_id=T01&receiver_id=S01&limit=500`

Сырые наблюдения, новые сверху. `limit` — `1..5000`.

```json
{"ok": true, "items": [
  {"tag_id": "T01", "receiver_id": "S01", "rssi": -60, "ts_ms": 1796563642000,
   "smoothed": -68.2, "distance_m": 2.58, "created_at": "2026-12-06 13:27:22"}
]}
```

### `GET /api/v1/observations.csv?tag_id=T01&receiver_id=S01`

До 5000 последних наблюдений в CSV, `Content-Type: text/csv; charset=utf-8`.
Колонки: `tag_id,receiver_id,rssi,ts_ms,smoothed,distance_m,created_at`.
Значения `smoothed`/`distance_m` округлены до одного знака.

## Админка (HTML, не API)

Страница `/` и `/admin` — статический `frontend/index.html` (HTML/CSS/JS
лежат отдельно от бэкенда). Остальные пути ниже возвращают HTML-фрагменты,
которые HTMX вставляет в блоки дашборда.

| Метод | Путь | Назначение |
|---|---|---|
| GET | `/`, `/admin` | дашборд из `frontend/index.html` |
| GET | `/static/<file>` | статика фронтенда: `styles.css`, `app.js`, `htmx.min.js` |
| GET | `/admin/stats` | фрагмент KPI-плиток |
| GET | `/admin/users` | фрагмент таблицы пользователей |
| POST | `/admin/users` | создание пользователя (`form-urlencoded`) |
| GET | `/admin/tags` | фрагмент таблицы меток |
| POST | `/admin/bind` | привязка метки (`tag_id`, `user_id`, `label`); `user_id=0` отвязывает |
| GET | `/admin/presence` | фрагмент присутствия |
| GET | `/admin/contacts` | фрагмент контактов |
| GET | `/admin/interactions` | фрагмент журнала событий |

## Коды ответов

| Код | Когда |
|---|---|
| `200` | успех |
| `201` | создан пользователь |
| `400` | невалидный JSON, нет обязательного поля, значение вне диапазона |
| `404` | неизвестный путь |
| `409` | конфликт (email уже есть) |

## Пример потока

```bash
B=http://127.0.0.1:8080
curl -s -X POST $B/api/v1/users -H 'Content-Type: application/json' -d '{"name":"Алиса"}'
curl -s -X POST $B/admin/bind -d 'tag_id=T01&user_id=1'
curl -s -X POST $B/api/v1/observations -H 'Content-Type: application/json' \
     -d '{"tag_id":"T01","receiver_id":"S01","rssi":-64}'
curl -s -X POST $B/api/v1/events -H 'Content-Type: application/json' \
     -d '{"kind":"exchange","tag_a":"T01","tag_b":"T02","receiver_id":"S01"}'
curl -s $B/api/v1/presence
curl -s "$B/api/v1/series?tag_id=T01&bucket_s=10&window_s=60"
curl -s $B/api/v1/observations.csv | head
```
