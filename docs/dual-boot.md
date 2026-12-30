# cig next to Windows or another Linux

The installer (Disk) shows which systems it finds on each disk. It looks at the partitions read-only, without
replaying a journal, and offers four ways:

| Way | What happens to what is there |
|---|---|
| **Erase the disk** | everything on it is lost |
| **Install alongside** | everything stays; cig goes into the largest free space, with an ESP of its own |
| **Use existing partitions** | you choose which one is `/` (formatted), the ESP, `/home` (kept or formatted) and swap; no partition is created or deleted |
| **By hand** | create, delete, keep and format partitions; folders for data partitions |

Every way ends with a picture of the disk now and afterwards and one line for each partition: created, FORMATTED,
DELETED, used as it is, or stays as it is. The same list comes again before the disk name is typed. Nothing is
written before that.

## Before you start

1. **Back up** what you cannot lose. No partitioning tool replaces that.
2. **Make room.** The installer uses free space (at least 20.5G, in one piece); it does not make partitions smaller yet
   (see [`ROADMAP.md`](../ROADMAP.md)). Windows: Disk Management (`diskmgmt.msc`), right click on `C:`, *Shrink
   Volume*, and leave the space unallocated. Linux: its own partition tool, from its live medium.
3. **Windows with BitLocker or device encryption** (many laptops have it on without having asked): get the recovery key
   (account.microsoft.com/devices/recoverykey, or `manage-bde -protectors -get C:`). Windows may ask for it
   once, because Secure Boot is off or the start order changed.
4. **Secure Boot has to stay off:** cig's kernel is not signed for it. Windows 10 and 11 run without it; some games
   and company policies want it on.
5. The computer has to start in **UEFI mode** and the disk needs a **GPT** table. An old MBR disk can only be erased;
   Windows converts its own with `mbr2gpt /convert /allowFullOS`.

## Which system starts

The installer asks which one starts by itself (with several others: the one the firmware starts now), and whether a **menu** is shown for 5 seconds at every start: Limine, installed
only for this (`limine`, among the components). Without the menu the other system is chosen in the firmware's own: a
key right after switching on, often F12, F11, F9, F8 or Esc. A system without an entry of its own is there under the
name of the disk, for example "UEFI Samsung SSD".

- **The systems are found by themselves:** `smoke` looks for boot loaders on the EFI partitions of the built-in disks (not of
  sticks and cards), read-only, and writes an entry for each. It looks again with every new kernel; after a system was
  added or removed: `doas smoke boot-menu`. An entry starts the other system's own loader, so its updates change nothing here.
- **Settings:** `limine.conf` in `EFI/cig` on cig's ESP (`doas mount /boot`): `timeout`, `default_entry` (the name of an entry), and
  everything in [Limine's manual](https://github.com/limine-bootloader/limine/blob/trunk/CONFIG.md). Smoke writes only between
  its two marks, and a name changed there stays. The entry editor is off: it could change how a system starts.
- **Windows with BitLocker** is started by the firmware (the computer restarts once more), not by the menu itself:
  otherwise Windows would see another program before it and ask for the recovery key.
- **No menu, although it was installed:** some firmware ignores new boot entries, or puts Windows first again after a Windows
  update. `doas smoke boot-menu` puts it first again; if cig starts directly, the firmware only knows the fallback path.
- **Without it again:** `doas smoke remove limine`.

The kernel is always `EFI/BOOT/BOOTX64.EFI` on its ESP, the path every firmware finds. That is why *Install alongside* makes
an ESP of its own: the other system's is not touched at all. On an ESP that is shared (*Use existing partitions*, *By
hand*) the file that was there stays as `EFI/BOOT/BOOTX64.before-cig.EFI`, and the other system starts from its own
folder and boot entry. An ESP whose only loader is that one file is refused: the other system would not start any more.

## When an install fails

When partitions were only added (*Install alongside*, or *By hand* without deleting or formatting), the table from before is
written back: the free space is there again, and the boot entry and the kept file are as before. That also holds after
Ctrl-C. When the power goes off instead, cig's unfinished partitions stay: choose *Use existing partitions*, which
suggests them, or delete them by hand.

## Afterwards

- **The clock is wrong in Windows.** Windows keeps local time in the computer's clock, cig (like every Linux by
  default) UTC. In Windows, in an administrator's console:
  `reg add "HKLM\SYSTEM\CurrentControlSet\Control\TimeZoneInformation" /v RealTimeIsUniversal /t REG_DWORD /d 1 /f`
- **Windows' files from cig:** `doas mount -t ntfs3 -o ro /dev/<partition> /mnt`. Read-only is the safe choice: with *Fast
  Startup* on, Windows only hibernates when it is shut down, and its disk must not be changed then.
- **Two cigs on one disk** need the kernel compiled for the machine: the generic one finds its system by the partition
  name `cig-root`. The second one's is named `cig-root-2`, which that kernel does not look for: the installer refuses that combination.
- **Removing cig:** delete its partitions (`cig-root`, `cig-home`, `cig-swap` and its ESP) with the other system's tool, and the
  entry "cig" in the firmware's settings. If the ESP is shared, rename `BOOTX64.before-cig.EFI` back (with
  several installs the newest is `BOOTX64.before-cig-2.EFI` and so on: the log of each names the one it kept).

## What was tested

In virtual machines, on throwaway disks: `src/installer/test/live.py` ([testing-installer.md](testing-installer.md)). The other
systems' partitions are compared byte for byte before and after installs that succeed, fail and are interrupted.
One is cut off in the middle and then repeated into the partitions it left, with `/home` kept, next to an encrypted one.
cig next to an installed Alpine Linux 3.25: cig starts by itself, Alpine from the firmware's menu, and its partitions
are the same byte for byte. Windows itself was not installed there (it is not free software): its boot files are
stand-ins.
