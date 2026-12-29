#!/usr/bin/busybox sh
# Runs once, right after the install, in place of a Linux's init: Android needs its own kernel,
# which the phone can only start from iOS. Shows up on USB for a moment (the installer waits for
# that), then restarts into iOS. Tuxidroid's Start takes it from there.
export PATH=/usr/bin
echo "Android is installed. Restarting." > /dev/tty0 2>/dev/null
sync; sleep 8; sync
mount -o remount,ro / 2>/dev/null
reboot -f
