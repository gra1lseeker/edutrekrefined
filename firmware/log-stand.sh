#!/usr/bin/env bash
set -u

if (( $# < 1 || $# > 2 )); then
  printf 'Запуск: bash log-stand.sh PORT [LOGFILE]\n' >&2
  exit 2
fi
port=$1
logfile=${2:-stand.log}
if [[ ! -c "$port" || "$logfile" -ef "$port" ]]; then
  printf 'Проверь путь к последовательному порту и имя файла журнала.\n' >&2
  exit 2
fi
if [[ -e "$logfile" && ! -f "$logfile" ]]; then
  printf 'Журнал должен быть обычным файлом: %s\n' "$logfile" >&2
  exit 2
fi
if ! exec {serial_fd}<>"$port"; then
  printf 'Не удалось открыть %s. Проверь права и закрой Serial Monitor.\n' "$port" >&2
  exit 1
fi
if ! settings=$(stty -g <&"$serial_fd"); then
  printf '%s не является терминальным устройством.\n' "$port" >&2
  exit 1
fi
trap 'stty "$settings" <&"$serial_fd" 2>/dev/null || true' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
if ! stty 115200 raw -echo <&"$serial_fd"; then
  exit 1
fi
if ! exec {log_fd}>>"$logfile"; then
  printf 'Не удалось открыть журнал %s.\n' "$logfile" >&2
  exit 1
fi
printf 'Запись из %s в %s. Остановка — Ctrl+C.\n' "$port" "$logfile" >&2
pending=
while true; do
  if IFS= read -r -t 1 -u "$serial_fd" line; then
    line=$pending$line
    line=${line%$'\r'}
    pending=
    printf '%s\n' "$line" >&"$log_fd" || exit 1
    printf '%s\n' "$line" || exit 1
  else
    status=$?
    if (( status <= 128 )); then break; fi
    pending+=$line
  fi
done
printf 'Чтение порта %s завершилось.\n' "$port" >&2
exit 1
