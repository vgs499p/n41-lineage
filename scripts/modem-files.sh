#!/usr/bin/env bash
# modem-files.sh SSH_COMMAND...: copies this phone's signed modem programs and ticket from its iOS
# to Android over adb. Run SSH_COMMAND with the phone in iOS to reach it, e.g. ssh root@phone.
#   modem-files.sh fetch DIR SSH_COMMAND...    (phone in iOS)
#   modem-files.sh push DIR                    (phone in Android, adb root)
# The files are private to the one phone: never in a repository or a release.
set -euo pipefail
what=${1:?fetch or push}; dir=${2:?folder}; shift 2
case $what in
  fetch) mkdir -p "$dir"; chmod 700 "$dir"
         "$@" 'cd /usr/local/standalone/firmware/Baseband/Mav5 && tar -cf - *.mbn bbticket.der' | tar -xf - -C "$dir"
         ls "$dir" ;;
  push)  adb root; adb wait-for-device
         adb shell 'mkdir -p /data/vendor/modem && chmod 700 /data/vendor/modem'
         adb push "$dir"/*.mbn "$dir"/bbticket.der /data/vendor/modem/
         adb shell 'chmod 600 /data/vendor/modem/*; restorecon -R /data/vendor/modem; modem-n41 --check' ;;
  *) echo "fetch or push" >&2; exit 2 ;;
esac
