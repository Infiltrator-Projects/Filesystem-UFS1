# UFS1 Common V2 and BOOT qualification

## Current source scope

The native hosted descriptor exposes CORE probe, mount/unmount, stat, list, read, create and write; VOLUME query, label retrieval and format; METADATA mode retrieval; ALLOCATION map; DEFRAG map, plan, execute, verify and recover; and a default format profile. The firmware reader remains read-only. Hosted mutation and relocation are restricted to supported native media and operation preconditions; these callbacks do not establish unrestricted writable UFS, complete journal recovery or physical-media qualification.

## Earlier reader and BOOT qualification record

The following describes the earlier read-only qualification baseline, not the full current operation surface. BOOT execution remains separately qualified; no fixed historical BOOT version is a current provider release requirement.

The source-owned native UFS1 filesystem engine supplies read-only Common V2
PROBE/MOUNT/UNMOUNT, STAT/LIST/READ and DEFRAG.MAP using authenticated
partition-relative bounded host I/O, genuine BSD inode/dirent records,
the UFS1 allocation map and indirect file block traversal. Independent
mounted volumes use non-recycled opaque tokens and distinct inventories.

The hosted and freestanding profiles compile the same native/ufs_native.c
and module/ufs_module.c. The installed UFS1.so includes a no-import
freestanding ELF embedded in .infiltrator_boot; production exports Common
V2 only. Historical V1, Linux kernel and worker sources remain in the
repository but are not shipped as runtime substitutes.

The unmodified production BOOT 0.1.77 validator qualifies both standalone
firmware and installed SO. Disposable OVMF reads an EFI-stub kernel and
initramfs from a real UFS1 test volume via the Common V2 module staged in
EFI/BOOT/drivers_x64, refuses corrupt-superblock media and verifies no
source-volume mutation. Portable Debian and CPU-native source RUN module
binaries must also pass the same validator. Immutable release publication
is gated on exact-commit hosted and OVMF success.

Physical Secure Boot signature/MOK integration remains a separate
environment-specific qualification; CI does not alter live NVRAM or ESP.
