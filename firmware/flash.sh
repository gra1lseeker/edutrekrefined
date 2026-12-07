#!/usr/bin/env bash
set -euo pipefail

usage() { echo 'Использование: bash flash.sh {T01|T02|S01} {--check|/dev/tty...}' >&2; exit 2; }
[[ $# == 2 ]] || usage
role=$1
port=$2
case "$role" in
  T01|T02) chip=esp32c3 ;;
  S01) chip=esp32s3 ;;
  *) usage ;;
esac
root=$(cd -- "$(dirname -- "$0")" && pwd)
cd "$root/prebuilt/$role"
sha256sum --check --strict SHA256SUMS
[[ "$port" != --check ]] || exit 0
[[ "$port" = /dev/* && -c "$port" ]] || usage
esptool_cmd=()
if [[ -x "$root/.venv/bin/python" ]]; then
  # env -u APPIMAGE: запуск из AppImage-окружения иначе ломает venv.
  esptool_cmd=(env -u APPIMAGE "$root/.venv/bin/python" -m esptool)
elif command -v esptool >/dev/null 2>&1; then
  esptool_cmd=(esptool)
elif python3 -c 'import esptool' >/dev/null 2>&1; then
  esptool_cmd=(python3 -m esptool)
else
  echo 'Не найден esptool. Создай окружение: python3 -m venv .venv && .venv/bin/pip install esptool' >&2
  exit 1
fi
echo "Запись $role ($chip) в $port"
exec "${esptool_cmd[@]}" --chip "$chip" --port "$port" write-flash \
  --flash-mode dio --flash-freq 80m --flash-size 4MB \
  0x0 bootloader.bin 0x8000 partitions.bin 0xe000 boot_app0.bin 0x10000 app.bin
