#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# run.sh <cig-modload> - which modules are chosen for which devices, in which order (-n)
set -eu
bin=$1
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
mkdir "$t/mod" "$t/opt"; : > "$t/bluetoothd"
chmod +x "$t/bluetoothd"; : > "$t/notexec"
cat > "$t/mod/modules.dep.bb" <<'END'
kernel/net/wifi-core.ko symbol:wifi_register symbol:wifi_free
rfkill

kernel/net/rfkill.ko symbol:rfkill_alloc

kernel/drivers/wifi-pci.ko pci:v00008086d00002725sv*sd*bc*sc*i* pci:v00008086d0000272Bsv*sd*bc*sc*i*
wifi_core

kernel/drivers/button.ko acpi*:LNXPWRBN:* acpi*:PNP0C0C:*

kernel/drivers/any-net.ko pci:v*d*sv*sd*bc02sc80i*

kernel/net/bluetooth.ko
rfkill

kernel/drivers/btusb.ko usb:v*p*d*dcE0dsc01dp01ic*isc*ip*in*
bluetooth

kernel/drivers/usb-any.ko usb:v0A5Cp*d*dc*dsc*dp*ic*isc*ip*in*

kernel/drivers/dash.ko platform:my_dev

END
fails=0
is() {   # is <what> <expected files, in order> <arguments>...
    what=$1 want=$2; shift 2
    got=$(CIG_MODDIR=$t/mod CIG_MODOPTS=$t/opt CIG_BLUETOOTHD=$bt "$bin" -n "$@" | sed 's#^.*/##; s/\.ko//' | tr '\n' ',')
    [ "$got" = "$want" ] || { echo "FAIL $what: got '$got', expected '$want'"; fails=1; }
}
wifi=pci:v00008086d00002725sv00008086sd00000024bc02sc80i00
btdev=usb:v0A5Cp21E8d0112dcE0dsc01dp01icE0isc01ip01in00
bt=$t/none
is "needed modules first, every match" rfkill,wifi-core,wifi-pci,any-net, "$wifi"
is "a glob in the bus name (acpi*:)" button, acpi:LNXPWRBN:
is "- and _ are the same" dash, platform:my-dev
is "no driver" "" acpi:PNP0000: serio:ty01
is "each module once" button,rfkill,wifi-core,wifi-pci,any-net, acpi:PNP0C0C: "$wifi" "$wifi"
is "no bluez: nothing for a Bluetooth device" button, "$btdev" acpi:LNXPWRBN:
is "the Bluetooth drivers alone" rfkill,bluetooth,btusb,usb-any, --bluetooth "$btdev" "$wifi"
bt=$t/bluetoothd
is "with bluez" rfkill,bluetooth,btusb,usb-any, "$btdev"
printf 'power=0\n' > "$t/opt/button"; echo blacklist > "$t/opt/any_net"
is "options, blacklist" "button power=0 ,rfkill,wifi-core,wifi-pci," acpi:LNXPWRBN: "$wifi"
is "by name" rfkill,wifi-core, wifi-core
rm "$t/opt/button"; echo blacklist > "$t/opt/acpi:LNXPWRBN:"
is "blacklisted for one modalias, not for another" button, acpi:LNXPWRBN: acpi:PNP0C0C:
printf '%5000s' blacklist > "$t/opt/button"
is "options too long to read: not loaded" "" acpi:PNP0C0C: 2>/dev/null
rm "$t/opt/button"
bt=$t/notexec
is "bluetoothd not executable: as without bluez" "" "$btdev"
bt=$t/none
printf 'kernel/cut.ko acpi*:PNP0C0C:*\n' > "$t/mod/modules.dep.bb"
is "an index that ends in the middle" "" acpi:PNP0C0C: 2>/dev/null
: > "$t/mod/modules.dep.bb"
is "an empty index" "" acpi:PNP0C0C: 2>/dev/null
# and it says so: rc.init makes a new index then
CIG_MODDIR=$t/mod CIG_MODOPTS=$t/opt CIG_BLUETOOTHD=$bt "$bin" -n acpi:PNP0C0C: > /dev/null 2>&1 && { echo "FAIL an empty index: no error"; fails=1; }
[ $fails = 0 ] && echo "modload: all tests passed"
exit $fails
