# Filesystem-UFS1

## Mandatory original operating-system compatibility

**Modern implementation; original filesystem behaviour; complete native compatibility.** This is a binding engineering requirement for this provider, not a claim that qualification is already complete.

- The authoritative target is the original on-disk format and the original operating system(s) for each supported historical version and variant. Use original specifications, manuals, reference implementations and observed original-system behaviour; a modern driver or utility is an independent oracle, not a substitute for the original system.
- Media created or modified by the Common V2 provider must be recognised and usable by the original system, and original-system media must be usable by the provider. Verify bidirectional creation, reading, writing, modification, remounting and native checking/repair wherever applicable. For non-file formats, apply the equivalent native lifecycle and semantics.
- Preserve native signatures, structures, allocation rules, metadata, names, limits, feature flags, ordering, recovery semantics and variant boundaries. Implement every applicable original feature; do not invent unsupported features or silently substitute another format. Default to the original-compatible profile; later legitimate native variants must be explicitly selected where necessary.
- Better algorithms, caching, memory management, indexing, allocation and defragmentation are encouraged only when their externally observable behaviour and resulting media remain fully compatible. No private on-disk journals, reserved-field markers, proprietary extensions or modernised format semantics. Do not consume reserved space contrary to original rules.
- The production implementation remains the canonical Common V2 shared object; no kernel VFS/FUSE, external formatter or alternate production engine may substitute for it. External implementations may be used as independent test oracles only.
- Qualification must include original-system interoperability on genuine hardware or an authentic original OS running in emulation/virtualisation, including both media origins, native limits and variants, and applicable native recovery/maintenance. Record OS/version, geometry, exact source revision, operations, evidence and limitations. Modern-tool exchange, internal tests, packaging, and publication are separate evidence; none alone establishes original-system parity. Never weaken tests or report unsupported operations as successful.
- Treat any discovered incompatibility as a defect, even after a stable release. Keep implementation completion, original-system interoperability and release status distinct; explicitly record unverified scope and do not claim full compatibility before it is demonstrated.

## C++20 Common V2 provider 1.0.65

One freestanding amd64 ELF exports only `infiltrator_filesystem_api_v2`. Boot uses the same `UFS1.so` with a read-only host. The hosted module uses the V2 host for memory, transfers, entropy, time and barriers. It requires no other provider, C++ runtime, kernel mount, FUSE process or external formatter.

The [Common V2 specification](docs/FILESYSTEM_COMMON_ABI_V2.md) and unmodified public header are pinned to [Libraries 40229eeab443](https://github.com/Infiltrator-Projects/Libraries/tree/40229eeab44333eb49039826aca43e6e70e5259b). The partition extension remains in this driver. The build checks inputs against [the recorded digests](tools/contracts.sha256).

## Operation contract

| Group | Operations |
| --- | --- |
| CORE | Probe, mount, unmount, stat, enumerate, read, create, write, remove, rename, truncate |
| VOLUME | Query, get or set label, sync, check, limited repair, scrub, trim and format |
| ALLOCATION | Partition-relative ranges, including partial pages |
| DEFRAG | Map, plan, execute, verify, release and recover |
| FORMAT_PROFILE | Default geometry, layout and format variant |
| METADATA | Get and set mode, owner, group and three timestamps, symbolic and hard links, user flags, device numbers, extended attributes and POSIX ACLs |
| SNAPSHOTS | List and read images, create, restore and remove an offline snapshot |
| Partition descriptor suffix | Plan a slot and write the GPT, both tables and protective MBR |

The host selects and confirms the device and must independently establish exclusive unmounted ownership before any write. Each slot planner checks its own filesystem geometry. The GPT writer accepts a mixed layout, writes the backup first and verifies it before changing the primary. Formatting is separate.

The registry issues opaque session and plan tokens. A non-blocking gate prevents reentrant changes, including a callback attempting to unmount its own session. Up to 32 read-only sessions may coexist. A writer excludes other sessions in the module. Consumers must negotiate groups and respect error returns. Optional features without capability bits are unavailable.

### UFS1

The reader distinguishes little- and big-endian UFS1 and rejects UFS2. It interprets cylinder groups, directory entries, direct addresses, three levels of indirect addressing and unallocated holes. Metadata calls report and update selected fields only. The timestamps are access, modification and inode change, stored as unsigned seconds and nanoseconds.

The default formatter creates little-endian UFS1 (variant 1). Request variant 2 explicitly for big-endian UFS1. The writer preserves the byte order advertised by the volume. The partition table and host API retain their own byte order. Both formats use one cylinder group from 16 MiB through 2 GiB. Beyond 2 GiB it balances the volume across groups of up to 2 GiB and writes an alternate superblock and independent maps for each. The formatter accepts up to 2,147,483,647 fragments at 8 KiB each (16 TiB minus 8 KiB). A sparse, anonymous host exercises that boundary and rejects an extra fragment. Native FreeBSD qualification covers up to 3 GiB. The largest geometries can require several GiB of host memory during the full ownership audit. Up to 128 MiB, volumes use 16 KiB blocks with 4 KiB fragments and 256 inode slots. Larger volumes use 64 KiB blocks, 8 KiB fragments and 512 inode slots per group. The writer recognises the first alternate superblock that FreeBSD newfs copies from the primary at byte 65,536 on volumes with 64 KiB blocks. The other copies must identify their own positions. The last block may contain fewer fragments. Only complete fragments are counted and the final sub-fragment bytes remain untouched and reserved. The first 8 KiB stay untouched. Labels use up to 31 printable ASCII bytes without a slash.

The writer also accepts compatible clean little-endian UFS1 volumes created by newfs with several cylinder groups. It checks each alternate superblock, native cluster summaries, all group maps, directory counts, names, link counts and ownership before editing. The modern write profile requires modern directory records, 60-byte short-link storage, no cylinder skew, supported summary offsets, compatible feature flags and enough host memory for the inode table and allocation audit. An exclusive writer remembers the last regular file lookup in the root. Replacing the inode table or starting recovery invalidates this entry. Read-only sessions always consult the disk. It supports nested directories, cross-directory moves, hard links to non-directory inodes, symbolic links up to 1023 bytes, sparse writes, truncate and removal. Direct, single-, double- and triple-indirect blocks are writable. The driver allocates pointer blocks only for populated subtrees and validates each level on remount. Defrag preserves holes and relocates a shared file once. Directories grow across direct and indirect blocks in 512-byte records up to the FreeBSD directory limit rounded down to 2,147,483,136 bytes. Each directory edit packs the names in order and allocates replacement blocks before retiring the old ones. The link count limit is 65,500. Symbolic link targets shorter than 60 bytes are stored inside the inode. Call readlink explicitly to read a target. The writer rejects directory cycles, duplicate names, inconsistent link counts, unsupported flags, pending frees and modifications to shared snapshot data. Dirty media stay locked during recovery. The initial root stays at its original address until it grows. Other geometries outside the write profile remain read-only.

Relocation stages replacement data and indirect blocks, verifies them and marks both superblocks dirty. It reserves both locations before swapping the inode pointers. It retires the old fragments after the pointer flush, updates group counts and publishes the clean copies. Recovery rebuilds free space from unique inode claims. It requires exclusive access and rejects inconsistent names, references, unsupported features and duplicate ownership. It cannot restore file contents after a partial ordinary write.

### FreeBSD soft updates

The format operation accepts 0 for the original default, 2 for soft updates and 10 for soft updates with journalling (SUJ). These match the FreeBSD FS_DOSOFTDEP and FS_SUJ flag bits. Each option also accepts FS_TRIM (0x400). That bit records the native preference for discard. Offline discard remains an explicit, checked Common V2 operation. Both byte orders retain their existing variant numbers. A fresh journal is a 4 MiB regular file named `/.sujournal` with a protected inode, fully allocated data and a native indirect block. The first 8 KiB of boot space stay untouched.

The provider edits clean, unmounted soft-update filesystems offline. It verifies the journal file, protects its name, content and allocation, checks the pending-free list and changes the mount epoch before editing metadata. There is no kernel dependency queue while offline. A subsequent clean FreeBSD mount activates the journal. For dirty SUJ media, the driver matches the journal inode to the mount epoch, scans sector headers, checks segment order and validates the active records before enabling explicit repair. Only complete segments can move the oldest live sequence. Recovery follows physical order across the wrap and stops at the first gap, excluding incomplete writes and later asynchronous completions. It rejects a missing oldest segment, duplicate active sequences and conflicting repeated headers. It can correct link counts, a newly created file’s uncommitted block count, stale sector counts bounded by that inode’s block records and unreferenced journalled fragments. A final FREEBLK can describe a detached single, double or triple indirect tree. The driver checks the logical block number and the live allocation map before following its pointers. Later allocations supersede those pointers. It never follows an unwritten NEWBLK as a tree. The SUJ orphan chain and a single final REMREF can identify regular files, symlinks, FIFOs, sockets and device inodes with no remaining names. A final REMREF can precede the on-disk link decrement. Recovery checks the inode map and storage ownership independently. It treats inline symlinks and device numbers as data. A detached directory needs either a zero-link orphan chain entry or the matching FreeBSD rmdir records for its name, dot and dotdot. A remaining child name needs its own unlink record at that parent and offset. Detached directories must lead back to a live parent. Surviving hard links retain the file. It rejects cycles and incompatible pending counts. The driver checks directory references, block pointers and allocation ownership independently, flushes corrections and updates the epoch. For a regular file, recovery applies the smallest outstanding truncate since the last sync and caps the result at the last populated block if tail pointers have already disappeared. It stages changed indirect blocks and verifies that re-extension cannot reveal the discarded tail. Trees with unproven ownership, disconnected directories without matching records and journals without a complete starting segment still require native recovery.

For unjournalled soft updates, a dirty volume with a valid mount time can enter explicit repair after a full namespace and ownership audit. Link counts may only be reduced. Zero-link pending files and unowned fragments must exactly match the pending inode and sector counters. A link deficit, an unexplained allocation or changed cylinder group prevents repair. The kernel interaction tests use FreeBSD little-endian UFS1. The big-endian tests use a standalone reader.

The metadata setter accepts the FreeBSD user flags for no dump, immutable, append-only, opaque directories and no unlink. Clear a user lock with a separate attributes-only request. The driver preserves system flags and protects the journal.

CORE can create FIFOs, socket entries and character or block device inodes. These are directory entries only. They never open a device or provide live socket or pipe I/O. Device inodes start with mode 0000. The METADATA property `system.device` uses `IfsFsDeviceNumberV2` with flags 0 and the FreeBSD UFS1 representation. The major number occupies bits 8 through 15, the minor number occupies the other bits of a nonnegative 32-bit device number. The setter rejects numbers that would lose bits. The Common V2 metadata group reads and writes FreeBSD v3 user and system extended attributes. Use user.name or system.name and zero flags. Values use the native per-inode generation and a fixed slot size chosen at first creation. The online kernel needs UFS_EXTATTR support to expose them. The driver protects the backing directory against ordinary namespace edits.

Without an ACL feature flag both ACL operations report unsupported. For POSIX.1e ACLs, format with FS_ACLS (0x10), optionally combined with the supported journal and trim flags. The ACL operations use the 388-byte FreeBSD oldacl representation in volume byte order. The driver checks named IDs, masks and permissions and synchronises the access ACL with the mode. The system.posix1e.acl_default property supplies directory defaults for new descendants.

For FreeBSD NFSv4 ACLs, format with FS_NFS4ACLS (0x100). The POSIX and NFSv4 flags are mutually exclusive. The ACL calls on this volume exchange the native 4,088-byte struct acl. Named and special allow and deny entries retain their order. The driver uses FreeBSD’s default PSARC rules for mode synthesis, inheritance and chmod. It accepts up to 124 entries on set and reads up to 254. A mode change replaces the extended ACL with a mode-derived ACL. The system.nfs4.acl property addresses the backing slot. Permission enforcement and checking the caller’s identity are host responsibilities. The tests check the disk representation with FreeBSD libc. The online UFS_EXTATTR path and older optional ACL policy are unqualified.

The snapshots group lists native FreeBSD snapshot inodes. Read the snapshot file with CORE for a view that resolves live blocks, saved copies and holes. On clean volumes with or without soft updates journalling, create up to 20 named snapshots in the root and remove self-contained snapshots by inode ID in any order. Each saved view represents older snapshots as empty files, excluding their storage from its group maps. Creation eagerly saves each allocated block, writes FreeBSD BLK_NOCOPY markers for free blocks and appends a native block list. This requires free space for the saved blocks and indirect tables. On the first offline edit with shared FreeBSD snapshots, the driver works from oldest to newest. It saves the remaining shared blocks and stages replacement indirect pages before committing the edit. A younger view no longer refers to storage retired by the older view. This also applies when adding a snapshot to a shared group or removing one. Defrag and trim require a self-contained snapshot. Revert resolves saved and shared blocks and requires an exclusive host and enough memory to validate the saved image in full before writing it back. Revert replaces the live contents, consumes the active snapshots and preserves the host boot prefix. FreeBSD SUJ snapshots retain the protected journal inode with zero length. Restore checks the journal identity and generation, verifies that its live blocks are free in the saved view, rebuilds an empty journal and checks the reconstructed volume before writing. Interrupted restore recovery remains unsupported. The separate fixed-group profile is described below.

### Berkeley 4.2BSD and 4.3BSD media

On recognised fixed-group 4.2BSD and 4.3BSD images, both read-only and writable mounts check the complete directory tree, all block ownership, summaries, group geometry, rotational counts and alternate superblock layouts. Berkeley mkfs leaves its clean byte at zero. The driver only accepts that convention after identifying and checking the original layout. It keeps the cylinder skew, rotational positions, 16-bit owners and directory name lengths, whole-second times and block-backed symlinks. It leaves the mount name and later superblock fields untouched. No FreeBSD ACLs, extended attributes, snapshots, journalling, FIFO creation, labels or trim are exposed on these volumes. Files are limited to signed 32-bit sizes.

The following variants select original little-endian VAX formatter settings. Each uses 512-byte sectors, preserves the first 8192 bytes and creates the historical root and lost+found directories. The default modern UFS1 formatter is unchanged.

| 4.2BSD variant | 4.3BSD variant | Block bytes | Fragment bytes | Sectors per track | Tracks per cylinder | Cylinders per group |
| --- | --- | --- | --- | --- | --- | --- |
| 3 | 4 | 8192 | 1024 | 32 | 16 | 16 |
| 5 | 6 | 4096 | 512 | 32 | 16 | 8 |
| 7 | 8 | 8192 | 2048 | 32 | 8 | 16 |
| 9 | 10 | 4096 | 4096 | 32 | 16 | 8 |
| 11 | 12 | 4096 | 1024 | 22 | 19 | 16 |
| 13 | 14 | 8192 | 1024 | 51 | 14 | 16 |

Supply an empty label and zero flags for 4.2BSD. The 4.3BSD formatter records a full 512-byte root directory and accepts the native fs_optim value of 0 (time) or 1 (space) as its format flag. The volume must fit signed 32-bit byte offsets. Small partitions need space for the inode table, summaries and both directories. Each group must have room for its metadata and data. The modern 16 MiB minimum applies only to variants 1 and 2. The VAX layouts have no private markers. Probe reports variant 3 for this family because later edits can make the original releases indistinguishable.

The separate interoperability test builds the original 1983 and 1986 Berkeley mkfs, ncheck and fsck programs with a host compatibility header and checked 32-bit disk layouts. Run it with `bash tests/berkeley.sh build/UFS1.so`. It downloads pinned test sources and checks their digests. With the same clock and blank media it compares every byte of ten 4.2BSD and eleven 4.3BSD images, including 128 KiB and 2 MiB partitions, the 15,884-sector RA81 root partition, partial cylinders, a multi-cylinder rotation pattern and both optimisation preferences. After edits, ncheck checks names and inode numbers. The read-only fsck harness requires all five phases and rejects extra diagnostics. These tools are only used in tests. The earlier fixed-group test checks both byte orders. The release test also boots archived 4.2BSD and 4.3BSD kernels in SIMH on a VAX-11/780. SIMH and the guest images are pinned and checksum-verified in the workflow. The 4.2BSD GENERIC kernel recognises ra0 and ra1. Each system therefore runs four cold boots with a fresh ra0 and one of the two disposable RA81 volumes attached at ra1. The simulator footer stays outside each guest disk. The test requires the Berkeley kernels to mount, edit and check both volumes, the provider to remount and edit both, and a separate cold boot to read, rename and check each result. Only the 15,884-sector first partition is presented to the provider. The emulator and guest images are test inputs only. The provider also interrupts relocation before and after switching block pointers and returns both repaired volumes to each original kernel for another mount, edit and fsck.

On fixed-group Berkeley media an exclusive mount can recognise a stale primary summary and a relocation with both copies reserved. It checks every directory, inode, indirect address, cylinder summary and rotational table before allowing explicit repair. The surviving references must independently account for the original amount of allocated space when reclaiming a reservation. Recovery verifies the maps again and regenerates the native summaries without adding a journal or changing the historical clean byte. The contract tests interrupt all eight flushes on both RA81 variants. Torn structures, duplicate claims and incomplete directory or inode updates still require native checks. Other historical settings and vendor variants remain unqualified.

## Volume maintenance

Scrub checks native metadata, then reads the full partition in bounded transfers. It stops on the first read or structure error. Ordinary file data has no general content checksum, so a successful scan cannot establish that its bytes have never changed.

Repair verifies a clean volume without writing. It shares the defrag recovery path for interrupted relocation and the soft updates cases above, then rechecks the result. Unsupported dirty states still require native recovery. Both operations take flags 0. Resize is unavailable.

Trim requires the host discard callback, an exclusive durable session and a newly audited allocation map that agrees with the mounted map. It rounds the requested range inward to whole physical sectors, skips live and reserved storage and respects the host transfer limit. A discard failure or cancellation can leave a partially trimmed range. The tests use only disposable memory and do not issue hardware discards.

## Interruption and growth

Defrag policy 0 requests contiguous data. Policy 10 requests adjacent free growth space rounded up to at least one public allocation unit per nonempty file. The extra gap stays out of other planned destinations and remains free after commit. Later filesystem activity can consume it. Verification checks the new layout, free space and native ownership.

A failed host write can leave partial data. Stop using a faulted session, unmount, preserve the image and inspect a fresh copy. Recovery is an explicit maintenance operation for supported interruption states. There is no private on-disk marker, journal or recovery file.

## Offline build and qualification

Use GCC with C++20 support, GNU Make, binutils and Bash on amd64 Linux. The provider builds offline with only the compiler’s freestanding headers and repository headers. The link excludes standard libraries. Each build rejects imports, shared library dependencies and exports other than the Common V2 entry point. Hosted tests use separate tools. Debian packaging also uses dpkg and xz. Sanitizers and PDF authoring tools are development-only. Builds use the reviewed [PDF](docs/UFS1.pdf). Its editable opening page is [GUIDE.svg](docs/GUIDE.svg). The previous technical reference follows with the original pagination. The [format notes](docs/UFS1-TECHNICAL-REFERENCE.md) and [historical material](docs/history/README.md) are separate from this build's implementation limits.

```
make
make check
make PROFILE=aggressive check
make sanitise
make packages
make run
make -s benchmark BASELINE=/absolute/path/to/released/UFS1.so > comparison.csv
make -s exchange BASELINE=/absolute/path/to/released/UFS1.so
```

Tests use disposable images. Each driver edits the other version's image during the exchange test. The benchmark alternates execution order and checks bytes after a fresh mount. Its memory host counts barriers and excludes physical storage latency. The combined rows include mount plus first create, read-only mount plus the first 64 KiB read, and a defrag session from mount through the initial map, relocation and unmount. As an optional fourth argument after the two module paths and format ID, the benchmark executable accepts an earlier build path to run all six orderings of three drivers.

The portable DEB installs only `/System/Filesystems/UFS1.so` and `/System/Resources/Documentation/Filesystem-UFS1.pdf`. The offline RUN from make run produces a CPU-native DEB offline with native tuning and link-time optimisation. It uses a writable /Temporary when available and otherwise a disposable temporary directory. It performs no installation, profiling, functional tests or media creation. The package tests run separately under an isolated dpkg root.

### GitHub releases

A push to main runs qualification before the release job publishes a portable DEB and a native installer RUN. The release installer fetches the exact Git revision, builds the package and uses dpkg to install and verify it. Use the following command to build without installing.

~~~sh
bash filesystem-ufs1-1.0.65-native-installer.run --profile aggressive --build-only --output packages
~~~

The release installer requires Git, the build tools listed above and a writable /Temporary directory. The offline runner is available separately through make run. Neither installer runs filesystem operations.

## Signed UEFI boot tests

The freestanding amd64 target uses the base instruction set for portable builds. The module explicitly disables the build host’s default CET code generation because Boot rejects the extra GNU property segment. The build checks for that segment after linking. The existing RELRO, non-executable stack and immediate binding options remain in force.

The release workflow extracts this revision's portable DEB and tests its single driver with the [pinned BOOT loader](https://github.com/Infiltrator-Projects/Boot/tree/81c8f77bf41bf36a36dcf314245d27d1740d4639). Each job uses a fresh QEMU guest and disposable OVMF variables. The test creates a filesystem, writes a signed EFI payload, boots it and requires successful exit from Boot Services. A second boot loads a distribution kernel and RAM disk from the filesystem and checks the kernel release and early userspace result. Both tests verify Common V2 selection and compare the data volume byte for byte afterwards.

The matrix covers 512 and 4096-byte logical sectors. Check the two signed boot jobs for the exact commit. These tests do not mount the volume as the kernel's root filesystem. They do not install packages or enrol keys on a user's computer.

## Qualification still required

Use disposable images only. The release workflow runs FreeBSD fsck, mounts generated media, follows links, modifies an existing file and creates a separate UFS1 image with newfs. The Linux job checks the returned files through both builds, writes a 17 MiB file across group boundaries and creates a sparse file at the triple-indirect boundary. A second FreeBSD VM checks and reads the results, including a directory with 390 aliases across direct and indirect blocks. Both builds edit driver-formatted and newfs images with soft updates and SUJ. The tests include 64 KiB newfs blocks, native TRIM flags and partial final blocks from both formatters with 512 reserved bytes at the end. FreeBSD checks the provider-created device entry, linked FIFO and immutable flag and repeats fsck after writing to each volume. The big-endian tests use independent UFS1 file reads with The Sleuth Kit. Native big-endian OS interoperability is unverified. See the workflow result for the exact revision. These tests do not qualify writes to arbitrary newfs layouts. The hosted ELF test uses Boot's Common V2 loader. Physical firmware boot, kernel root mounting, full native repair, physical power interruption and the full range of variants remain unverified.
