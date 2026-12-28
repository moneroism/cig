# Testing the installer

Three layers, from quick to thorough. All of them exit with 0 only when everything passed.

| What | Where | Time | Command |
|---|---|---|---|
| partition logic, sizes, answers, account names | host | seconds | `make -C src/installer test` |
| every screen, with wrong and unusual input | VM, install medium | ~1 min | `screens.py` |
| real installs that go wrong, and right ones after them | VM, install medium | ~35 min | `live.py` |

What the installer reads has fuzz targets, `test/fuzz/run.sh <target> 600`: `answers` (the answers file), `disk` (partition
tables), `wifi` (names of networks in range), `other` (other systems' files, the firmware's boot entries, the kernel's log,
time zones). `test/fuzz/run.sh all` runs these and smoke's and pledge's; `test/fuzz/run.sh asan` puts every input
kept so far through them once more under AddressSanitizer (needs libasan, about a minute).

## The virtual machine

`screens.py` and `live.py` run the real `cig-install`, the program that erases disks. They refuse
to start anywhere but as root on the install medium inside a QEMU virtual machine. **Everything on
that VM's disks is erased.** It needs

- the ISO as a CD, UEFI firmware, 3 GB of RAM, a network card (user networking is enough);
- empty disks (sparse files made with `truncate -s`): 10, 20, 22, 40 and 64 GiB for `screens.py`;
  `live.py` uses those of 22, 40 and 64 GiB. `screens.py` puts stand-ins of other systems on the 64 GiB one first. The 22 GiB one is best an NVMe disk with sectors of
  4096 bytes (`-device nvme,logical_block_size=4096,physical_block_size=4096`): BusyBox's
  mkfs.vfat made an ESP on such disks that had no UUID, found this way;
- packages that are not released yet: an image with the package files, mounted on `/var/cig/pkgs`.

## Running

In the VM, with `src/installer/test` copied to a folder:

    python3 screens.py                    # all cases, six at a time
    python3 screens.py hostname swap      # those with one of these texts in their name
    python3 live.py                       # one list of cases per disk, at the same time
    python3 live.py "network goes away"

One of the two at a time: a disk that `live.py` installs to is in use, and the installer refuses it.

To test a changed installer without a new ISO, compile it there (the medium has the compiler) and
mount it over the one of the medium. `/tmp` is noexec, so it has to lie on a tmpfs elsewhere:

    make -C src/installer
    mount -t tmpfs tmpfs /mnt && cp src/installer/cig-install /mnt/
    mount --bind /mnt/cig-install /usr/share/cig/installer/cig-install

## Adding a case

`tui.py` is the driver: a pseudo terminal and as much of `TERM=linux` as ncurses uses. A case is a
function with `@case("what is expected")`; it presses keys (`t.key`, `t.enter`, `t.pick`) and looks
at the screen's text (`t.see`, `t.no`, `t.value`). A failed case prints the screen and its last
keys. `t.menu()` and `t.open()` do the required steps (disk, identity, time zone) with ordinary answers when
the case left them open. Every bug found in the installer gets one: here if it needs a screen or a disk, in
`disk_test.c` / `scenarios.txt` if the logic alone shows it.

What a case should check: the input is refused or taken as meant, the message says what is wrong,
the next try works without starting again, the other settings are still there, and the disk is
untouched, or holds a whole system.

## Not covered

- WiFi with a real access point (the parsing is tested on the host), Secure Boot firmware.
- A disk that fails while it is written to.
- Kernel and package compilation on the machine (`compile = yes`, hours).
