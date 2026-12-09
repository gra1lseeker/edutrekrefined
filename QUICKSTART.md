# Быстрый старт — 5 минут

Проверено на Ubuntu 24.04, GCC 15. Внешних сервисов не требуется: SQLite,
JSON-библиотека и HTMX лежат внутри архива.

## 1. Сервер и веб-панель

```bash
cd backend
make
./bin/edutrek-backend --port 8080 --db edutrek.db --log edutrek.jsonl
```

Открыть <http://127.0.0.1:8080/>. Должны появиться KPI-плитки и пустые
таблицы, ошибок в консоли нет.

Проверка API:

```bash
curl http://127.0.0.1:8080/api/v1/health
curl http://127.0.0.1:8080/api/v1/stats
```

## 2. Первый сценарий без железа

```bash
B=http://127.0.0.1:8080
curl -s -X POST $B/api/v1/users -H 'Content-Type: application/json' -d '{"name":"Алиса"}'
curl -s -X POST $B/api/v1/users -H 'Content-Type: application/json' -d '{"name":"Боб"}'
curl -s -X POST $B/admin/bind -d 'tag_id=T01&user_id=1'
curl -s -X POST $B/admin/bind -d 'tag_id=T02&user_id=2'

# телеметрия: метка T01 рядом с ресивером S01
for rssi in -72 -68 -64 -60; do
  curl -s -X POST $B/api/v1/observations -H 'Content-Type: application/json' \
       -d "{\"tag_id\":\"T01\",\"receiver_id\":\"S01\",\"rssi\":$rssi}"
done

# обмен контактами
curl -s -X POST $B/api/v1/events -H 'Content-Type: application/json' \
     -d '{"kind":"exchange","tag_a":"T01","tag_b":"T02","receiver_id":"S01"}'

curl -s $B/api/v1/presence
curl -s $B/api/v1/contacts
```

В веб-панели появятся Алиса в зоне, контакт и событие; на графике — линия
сглаженного RSSI.

## 3. Прошивка бейджей и ресивера

Готовые образы лежат в `firmware/prebuilt/`. Нужен Python-модуль esptool:

```bash
cd firmware
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt

bash flash.sh T01 /dev/ttyACM0    # первый C3
bash flash.sh T02 /dev/ttyACM0    # второй C3 (подключить по одному)
bash flash.sh S01 /dev/ttyACM0    # ресивер
```

Проверка образов без платы: `bash flash.sh T01 --check`.

Если порт не открывается — `sudo usermod -aG dialout "$USER"` и повторный
вход, либо `sudo chmod 666 /dev/ttyACM*` на время опыта.

## 4. Живые данные с ресивера

```bash
# из корня архива; venv создан на шаге 3 в firmware/.venv
firmware/.venv/bin/python backend/tools/receiver_bridge.py \
    --port /dev/ttyACM2 --api http://127.0.0.1:8080 --mode median
```

Без платы можно прогнать сохранённый журнал:

```bash
firmware/.venv/bin/python backend/tools/receiver_bridge.py \
    --replay firmware/stand.log --dry-run
```

Для непрерывного RSSI с S01 прошей актуальный `firmware/Receiver/Receiver.ino`
через Arduino IDE. Старый готовый образ поддерживается в режиме редких
измерений из событий. Сравнение пяти режимов на синтетике:
`python3 backend/tools/compare_rssi.py`.

## 5. Тесты

```bash
make -C backend test     # фильтры + smoke API
make -C firmware test    # логика событий и очередь ресивера
```

## Если что-то не работает

| Симптом | Причина и решение |
|---|---|
| `frontend not found` | запускать из `backend/`; каталог `frontend/` должен быть рядом |
| `db open failed` | нет прав на каталог — укажите другой `--db /tmp/edutrek.db` |
| `cc1plus: not found` | Makefile сам добавляет `-B`/`-I`; при необходимости `make TOOLCHAIN=...` |
| панель пустая, API отвечает | обновите страницу: HTMX подгружает блоки после загрузки |
| нет событий с ресивера | проверьте порт (`ls /dev/ttyACM*`), права и что запущен мост |
| `No module named esptool` | активируйте venv: `.venv/bin/python`, а не системный python |

Подробности: `backend/README.md`, `backend/docs/API.md`,
`backend/docs/TIMESERIES.md`, `firmware/README.md`.
