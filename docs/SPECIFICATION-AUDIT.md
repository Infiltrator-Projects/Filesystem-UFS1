# UFS1 specification audit

Reviewed 31 December 2026. **Full original-system compatibility remains open.** Common V2 is the interface. The format, its native implementations and their recovery behaviour determine these requirements.

| Evidence | Rows | Interpretation |
|---|---:|---|
| Native | 39 | The named operating system exercised this specific case in an exchange suite. Wider configurations remain separate. |
| Tested | 55 | Implementation with a reproducible fixture, independent utility or local regression. Native equivalence is unproven. |
| Partial | 20 | Only some cases work or qualification is incomplete. The result column identifies the gap. |
| Open | 2 | A function or an entire qualification target is missing. The nearest relevant path is given for review. |
| Total | 116 | Counts describe this inventory. They are neither weighted estimates nor an exhaustive count of OS behaviours. |

Rows have stable IDs within each section. Each statement applies only to the cases named. A test link identifies the procedure or the nearest implementation boundary. For new cases, require the corresponding job to finish on the exact source tree before counting an operating-system result. A green build by itself changes no classification.

### Reference set and evidence

The original targets are Berkeley FFS as shipped in 4.2BSD on the VAX in 1983 and 4.3BSD in 1986. Read [4.2BSD](https://github.com/dspinellis/unix-history-repo/tree/688d422e29b5a00a8b3112d96fde7e442099d1bd/usr/src) and [4.3BSD](https://github.com/dspinellis/unix-history-repo/tree/e7fc404b85bcd41c7723bb05136cd36bade9eae7/usr/src) separately. [Source and hash pins](../tests/berkeley.sh) identify the actual mkfs, ncheck, fsck and headers. The original sources run with a host compatibility layer. The [VAX procedure](../tests/vax.py) boots original kernels, checks and edits the system and exchange partitions, and returns them to the provider.

For later UFS1 use the [FreeBSD 14.5 FFS and UFS code](https://github.com/freebsd/freebsd-src/tree/releng/14.5/sys/ufs), [newfs](https://man.freebsd.org/cgi/man.cgi?manpath=FreeBSD+14.5-RELEASE&query=newfs&sektion=8), [fsck_ffs](https://github.com/freebsd/freebsd-src/tree/releng/14.5/sbin/fsck_ffs), [tunefs](https://man.freebsd.org/cgi/man.cgi?manpath=FreeBSD+14.5-RELEASE&query=tunefs&sektion=8) and [mksnap_ffs](https://man.freebsd.org/cgi/man.cgi?manpath=FreeBSD+14.5-RELEASE&query=mksnap_ffs&sektion=8). The FreeBSD guest selector is major release 14. Use the job log to identify the actual point release. FreeBSD optional features do not apply to VAX media.

[Baseline run 52745606132](https://github.com/Infiltrator-Projects/Filesystem-UFS1/actions/runs/52745606132) used revision [9c6822e](https://github.com/Infiltrator-Projects/Filesystem-UFS1/commit/9c6822ef070104c8da1f1f3208ec9801edf3e73b). [Run 52751508777](https://github.com/Infiltrator-Projects/Filesystem-UFS1/actions/runs/52751508777) at [d2b56f7](https://github.com/Infiltrator-Projects/Filesystem-UFS1/commit/d2b56f74290c6a43d54aa46e7bff079e2d17f60c) also verified the four recovered trees in both original kernels. The two logs record 48 cold boots and 96 native fsck passes in total. The host comparisons span ten 4.2BSD images and eleven 4.3BSD images. The guest matrix pairs six layouts per release with two partition origins, each with an outward and return boot. Running under SIMH does not verify physical controllers. The [format table](../README.md) describes exact parameters.

[Release 1.0.74 qualification](https://github.com/Infiltrator-Projects/Filesystem-UFS1/actions/runs/52790841714) exercised 48 cold VAX boots, 96 native filesystem checks, device numbers, socket links, file replacement, double-indirect reads and truncation. FreeBSD also wrote and remounted each grown newfs volume.

## Berkeley disk geometry and formatting

Compare sys/h/fs.h structures fs, cg and csum, etc/mkfs.c routines mkfs, initcg and fsinit, and the block and fragment accounting in ufs_subr.c and ufs_tables.c. Each paired selector below lists 4.2BSD first. Sizes are bytes followed by sectors per track, tracks and cylinders per group.

| ID | Evidence | Required behaviour | Audit result and remaining boundary | Code or test |
|---|---|---|---|---|
| B-01 | Native | 4.2BSD initial namespace | Root has 44 logical bytes. The kernel traverses the directory, creates files and returns the image. | [berkeley.cpp](../tests/berkeley.cpp), [vax.py](../tests/vax.py) |
| B-02 | Native | 4.3BSD initial namespace | Root spans a full 512-byte directory sector. Kernel writes and native fsck exercise the 1986 layout. | [berkeley.cpp](../tests/berkeley.cpp), [vax.py](../tests/vax.py) |
| B-03 | Native | Selectors 3 and 4 | 8192/1024, 32 × 16 × 16. Exchange the RA81 data partition in both directions. | [vax.py](../tests/vax.py) |
| B-04 | Native | Selectors 5 and 6 | 4096/512, 32 × 16 × 8. Exercise eight fragments per block. | [vax.py](../tests/vax.py) |
| B-05 | Native | Selectors 7 and 8 | 8192/2048, 32 × 8 × 16. Check the changed group boundary. | [vax.py](../tests/vax.py) |
| B-06 | Native | Selectors 9 and 10 | 4096/4096, 32 × 16 × 8. One fragment per block. | [vax.py](../tests/vax.py) |
| B-07 | Native | Selectors 11 and 12 | 4096/1024, 22 × 19 × 16. Preserve track skew and rotations. | [vax.py](../tests/vax.py) |
| B-08 | Native | Selectors 13 and 14 | 8192/1024, 51 × 14 × 16. Exercise partial cylinders. | [vax.py](../tests/vax.py) |
| B-09 | Tested | Sector and group conversion | Verify shifts, masks, block to sector conversion and cylinder bounds in the historical formatter comparison. | [berkeley.hpp](../src/berkeley.hpp), [berkeley.sh](../tests/berkeley.sh) |
| B-10 | Tested | Reserved boot prefix | Check every byte of the first 8192 bytes with nonzero input during format. | [berkeley.cpp](../tests/berkeley.cpp) |
| B-11 | Native | System partition bootability | Compare the complete vmunix and boot area on the original RA81 image before and after the write and return boot. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| B-12 | Tested | Primary and redundant superblocks | Write each copy at its skewed location and compare the entire image at fixed time. | [berkeley.hpp](../src/berkeley.hpp), [berkeley.cpp](../tests/berkeley.cpp) |
| B-13 | Tested | Fixed cylinder group | Validate magic at byte 980 and the fixed inode and fragment tables. Reject inconsistent boundaries. | [berkeley.cpp](../tests/berkeley.cpp), [berkeley.hpp](../src/berkeley.hpp) |
| B-14 | Tested | Free runs and rotation counts | Recompute cylinder totals, eight rotational positions and fragment summaries against mkfs and fsck. | [berkeley.hpp](../src/berkeley.hpp), [berkeley.sh](../tests/berkeley.sh) |
| B-15 | Tested | Reserved inodes and root allocation | Reserve inode zero and one. Populate inode two and lost+found with the expected modes and counts. | [berkeley.hpp](../src/berkeley.hpp), [berkeley.cpp](../tests/berkeley.cpp) |
| B-16 | Tested | Small and final partial groups | Original mkfs comparisons include 128 KB, 2 MB and 15,884 sectors. Reject groups that cannot contain required metadata. | [berkeley.cpp](../tests/berkeley.cpp), [berkeley.sh](../tests/berkeley.sh) |
| B-17 | Tested | Time and space preference | Format with both 4.3BSD optimisation preferences. Change minimum free space, rotational delay, contiguity and blocks per group on both revisions. Only 4.3BSD writes fs_optim. Compare the entire result with each original tunefs, including -A. | [berkeley.hpp](../src/berkeley.hpp), [tunefs.hpp](../src/tunefs.hpp), [berkeley.sh](../tests/berkeley.sh), [tunefs.hpp](../tests/tunefs.hpp) |
| B-18 | Tested | Allocation policy | Directory distribution, inode and fragment rotors, smallest partial run, section and rotational preferences, quadratic and fallback searches, quota charges and reserved-space enforcement. Against each original kernel compare six geometries, 36 directory placements, the overflow order and 2,304 preferences. Replacement uses fresh space until publication. | [placement.hpp](../src/placement.hpp), [berkeley-placement.cpp](../tests/berkeley-placement.cpp), [berkeley.sh](../tests/berkeley.sh), [berkeley-limits.hpp](../tests/berkeley-limits.hpp) |
| B-19 | Tested | Other original mkfs inputs | Supply nsect, ntrak, bsize, fsize, cpg, minfree, rps and nbpi through the original positional interface. 4.3 also accepts the optimisation flag. Six additional whole-image comparisons cover custom densities, one-track and odd-sector media. This covers mkfs inputs within the fixed-group VAX limits, not every hardware disk table. | [berkeley.hpp](../src/berkeley.hpp), [volume.hpp](../src/volume.hpp), [berkeley-parameters.cpp](../tests/berkeley-parameters.cpp), [berkeley.sh](../tests/berkeley.sh) |
| B-20 | Partial | Historical upper limits | Exercise signed 32-bit EOF, direct and indirect boundaries, link saturation and 94 percent of available space with different caller identities. Near-maximum multi-group devices and full original guest capacity tests remain open. | [berkeley-limits.hpp](../tests/berkeley-limits.hpp), [writer.hpp](../src/writer.hpp) |
| B-21 | Open | Alternate architecture qualification | No native big-endian Berkeley kernel round trip for the historical fixed-group writer. | [vax.py](../tests/vax.py) |

## Berkeley inodes, data and directory rules

Use sys/h/inode.h (icommon, dinode and IFMT), sys/h/dir.h (direct, DIRSIZ, DIRBLKSIZ and MAXNAMLEN), ncheck and the VAX kernel. Legacy and modern fields that share offsets have different meanings.

| ID | Evidence | Required behaviour | Audit result and remaining boundary | Code or test |
|---|---|---|---|---|
| I-01 | Tested | Dinode interpretation | Check 128-byte inode locations, sector counts and file type bits independently of later dynamic groups. | [historical.cpp](../tests/historical.cpp), [berkeley.cpp](../tests/berkeley.cpp) |
| I-02 | Tested | Old UID and GID | Read 16-bit identities. The setter refuses out-of-range values without narrowing. | [historical.cpp](../tests/historical.cpp), [writer.hpp](../src/writer.hpp) |
| I-03 | Native | Modes and privileged changes | The VAX guests confirmed ordinary user modes, inherited group, set-ID clearing, sticky directory differences and chown on both sides of the exchange. Local tests add supplementary groups, distinct real and effective UIDs, traversal and shared handles. | [credentials.hpp](../src/credentials.hpp), [credentials.hpp](../tests/credentials.hpp), [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| I-04 | Tested | Time representation | Represent both signed limits and pre-epoch seconds without writing the adjacent reserved words. Automatic create, write, metadata and directory updates use whole seconds. Refuse fractional setters and clock overflow. | [writer.hpp](../src/writer.hpp), [berkeley-limits.hpp](../tests/berkeley-limits.hpp), [flags-time.hpp](../tests/flags-time.hpp) |
| I-05 | Tested | Generation and spare words | Both Berkeley inode headers reserve five words from byte 108. Preserve them across edits, deletion and reuse in all twelve selectors. Later generation counters belong to the FreeBSD layout. | [berkeley-limits.hpp](../tests/berkeley-limits.hpp), [writer.hpp](../src/writer.hpp) |
| I-06 | Native | Regular files and sharing | Native and provider appends are visible through both hard-link names after a cold restart. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| I-07 | Tested | Direct addresses and fragment tails | Check direct claims and sector totals against original fsck. Every possible end-fragment transition has not been replayed on VAX. | [berkeley.cpp](../tests/berkeley.cpp), [writer.hpp](../src/writer.hpp) |
| I-08 | Native | Single indirect addressing | Read and compare the complete original multi-block kernel across reboots. | [vax.cpp](../tests/vax.cpp) |
| I-09 | Native | Double and triple indirection | On VAX, read double-indirect data for all six geometries on both media origins in both releases. Local tests reach the signed file-size ceiling. Triple-indirect data exceeds that ceiling for these blocks and is tested on later FreeBSD platforms. | [berkeley-limits.hpp](../tests/berkeley-limits.hpp), [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py), [newfs-edit.cpp](../tests/newfs-edit.cpp) |
| I-10 | Tested | Sparse growth and truncate | Exercise single and double-indirect boundaries, sparse extension, truncation, hole reads, re-extension and a full-volume failure on every selector. Both VAX kernels read and truncate the double-indirect files. | [berkeley-limits.hpp](../tests/berkeley-limits.hpp), [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| I-11 | Native | Historical directory entries | The native kernel reads old 16-bit name lengths, traverses dot entries and edits variable records on 512-byte boundaries. | [vax.py](../tests/vax.py), [vax.cpp](../tests/vax.cpp) |
| I-12 | Tested | Names and path traversal | Byte names through 255, 1023-byte paths, slash and dot handling, relative and absolute symlink expansion, eight-link budget, loops, dangling targets, final link metadata and moves through aliases. The host boundary rejects attempts to leave root. | [namei.hpp](../src/namei.hpp), [berkeley-limits.hpp](../tests/berkeley-limits.hpp), [vax.py](../tests/vax.py) |
| I-13 | Native | Directory creation and moves | Move a file from a native-created subdirectory and verify a second rename under the guest kernel. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| I-14 | Native | Directory deletion and rename conflicts | Check emptiness, type, descendants and sticky removal. Removing an open directory truncates the entries and sets the link count to zero in both VAX guests. Verify replacement, multiple old cursors, name reuse and final-close retry locally. | [writer.hpp](../src/writer.hpp), [handles.hpp](../src/handles.hpp), [handles.hpp](../tests/handles.hpp), [vax.cpp](../tests/vax.cpp) |
| I-15 | Native | Long-form symbolic links | The VAX resolves a block-backed provider link. No modern inline link encoding is used. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| I-16 | Tested | Hard-link ceiling | Reach 32767 names on one inode. Reject the next link without writes and test removal, reuse and a cold audit. Both Berkeley kernels use a signed short, with no separate EMLINK test in their link paths. Overflow is refused. | [berkeley-limits.hpp](../tests/berkeley-limits.hpp), [writer.hpp](../src/writer.hpp) |
| I-17 | Native | Block and character devices | Both VAX kernels decoded, removed and recreated the two device records on both media origins. The provider verified type, major and minor on return. No I/O was issued to the devices. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| I-18 | Native | Socket inodes | 4.2BSD and 4.3BSD each compiled a local datagram socket test and bound a pathname on both volume origins. Guest hard links and the provider-created socket survive a full native check and provider remount. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| I-19 | Tested | Later features on original media | Reject FIFO creation, modern ACLs, xattrs, volume labels and snapshots without writes. | [berkeley.cpp](../tests/berkeley.cpp) |
| I-20 | Tested | Historical disk quotas | VAX 20-byte quotas, hard and soft limits, ownership, warning counters, explicit usage, warning and login events and table growth through UID 65535. The host supplies login events and terminal output. | [quotas.hpp](../src/quotas.hpp), [quotas.hpp](../tests/quotas.hpp), [vax.cpp](../tests/vax.cpp) |

## Original fsck phases and recovery

Compare 4.2BSD etc/fsck.c and 4.3BSD etc/fsck/setup.c, pass1.c, pass1b.c, pass2.c, pass3.c, dir.c, pass4.c and pass5.c. Clean mount, refusal and successful repair are distinct outcomes.

| ID | Evidence | Required behaviour | Audit result and remaining boundary | Code or test |
|---|---|---|---|---|
| R-01 | Tested | Preflight consistency | The historical clean byte may be zero. Require matching geometry and cross-check the complete allocation and namespace before ordinary use. | [writer.hpp](../src/writer.hpp), [berkeley.cpp](../tests/berkeley.cpp) |
| R-02 | Tested | Setup and backup selection | Select an alternate by sector on single and multiple groups. Read through an inaccessible primary, rebuild erased sectors using live totals and repair multiple damaged geometry words. Replay interrupted writes. Reject conflicting geometry and unverifiable targets. | [alternate.hpp](../src/alternate.hpp), [berkeley.hpp](../src/berkeley.hpp), [selected-super.hpp](../tests/selected-super.hpp), [berkeley-alternates.hpp](../tests/berkeley-alternates.hpp), [berkeley.cpp](../tests/berkeley.cpp), [vax.cpp](../tests/vax.cpp) |
| R-03 | Native | Pass 1 sector counts | Reconstruct di_blocks from the inode tree and check the repaired partition on a guest return boot. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| R-04 | Tested | Pass 1 invalid inodes | Explicit salvage,clear removes untyped payloads, unknown modes, impossible sizes and out-of-range addresses. Refuse unreadable metadata. Original 4.2 and 4.3 checkers accept all 21 repaired fixtures. | [salvage.hpp](../src/salvage.hpp), [berkeley-clear.hpp](../tests/berkeley-clear.hpp), [berkeley.sh](../tests/berkeley.sh), [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| R-05 | Tested | Pass 1b duplicate blocks | Explicit salvage separates repeated file data and index pages through double indirection. Existing contents are copied to independently free storage. Contradictory roles and shared directory pages are refused. | [salvage.hpp](../src/salvage.hpp), [berkeley-salvage.hpp](../tests/berkeley-salvage.hpp) |
| R-06 | Tested | Pass 2 directory structure | Recover confirmed root type, dot entries, invalid or duplicate names and torn sectors. The clearing option drops unusable entries and reattaches displaced live files. Check all surviving contents after 64 cold retries. | [salvage.hpp](../src/salvage.hpp), [berkeley-clear.hpp](../tests/berkeley-clear.hpp), [berkeley.sh](../tests/berkeley.sh), [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| R-07 | Native | Pass 3 single detached tree | Reconnect an intact subtree to lost+found and read the same leaf through a surviving outside hard link. | [berkeley-reconnect.hpp](../tests/berkeley-reconnect.hpp), [vax.py](../tests/vax.py) |
| R-08 | Native | Pass 3 multiple detached roots | Read the shared leaf through four recovered roots from two parents in each original guest. The separate failure fixture also recovers 35 detached files. | [berkeley-reconnect.hpp](../tests/berkeley-reconnect.hpp), [vax.py](../tests/vax.py) |
| R-09 | Tested | Pass 3 retry after interruption | Nine write and eight flush failures on both RA81 selectors must each converge byte-for-byte on the uninterrupted repair. | [berkeley-reconnect.hpp](../tests/berkeley-reconnect.hpp), [berkeley.cpp](../tests/berkeley.cpp) |
| R-10 | Tested | Pass 3 disconnected cycles | Find cycles from forward edges, cut one arc into the lowest-numbered cycle member and reconnect that directory. Preserve the remaining subtree and recount both parents. Reject multiple incoming names for a directory. | [salvage.hpp](../src/salvage.hpp), [berkeley-salvage.hpp](../tests/berkeley-salvage.hpp), [vax.cpp](../tests/vax.cpp) |
| R-11 | Tested | Lost+found space and naming | Create a missing lost+found with mode 0755, allocate more fragments, and preserve a pre-existing padded inode name using a unique numeric suffix. Test both destinations with 34 orphans and 83 cold retries. | [salvage.hpp](../src/salvage.hpp), [berkeley-salvage.hpp](../tests/berkeley-salvage.hpp) |
| R-12 | Native | Pass 4 single missing name | Read recovered nonempty file bytes in the original guests after reconnection. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| R-13 | Tested | Pass 4 multiple orphans | Exercise 35 detached files, collisions, media changes, a failed publication and a cold retry with intact data. | [berkeley.cpp](../tests/berkeley.cpp) |
| R-14 | Tested | Pass 4 orphan eligibility | Reconcile orphan counts including zero and excess links against the complete forward graph. Preserve empty regular files, devices, sockets, symlinks and shared files. Refuse impossible counts or allocation. | [salvage.hpp](../src/salvage.hpp), [berkeley-salvage.hpp](../tests/berkeley-salvage.hpp), [berkeley-tail.hpp](../tests/berkeley-tail.hpp) |
| R-15 | Native | Pass 4 link counts | Recount names and parent references and have the guests check the corrections. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| R-16 | Native | Pass 5 allocation summaries | Rebuild maps and totals and return the repaired volume for native verification. | [vax.cpp](../tests/vax.cpp), [vax.py](../tests/vax.py) |
| R-17 | Tested | Pass 5 byte comparison | Twelve independent damage cases on each of 21 images must restore every byte. Recheck the media before publishing repairs. | [berkeley.cpp](../tests/berkeley.cpp), [berkeley.sh](../tests/berkeley.sh) |
| R-18 | Partial | Multi-fault recovery | Combined maps, counts, cycles, duplicate blocks and torn directory cases have cold interruption tests. Cross-role claims, unidentified root data and overlapping faults outside these cases remain unresolved. | [salvage.hpp](../src/salvage.hpp), [berkeley-salvage.hpp](../tests/berkeley-salvage.hpp), [berkeley-clear.hpp](../tests/berkeley-clear.hpp) |
| R-19 | Tested | Reconstruct primary geometry | Require at least two agreeing backups and audit the reconstructed namespace, allocation and summaries. Compare the entire partition after a multi-field repair and a cold retry between sectors. Refuse changed evidence and unrelated damage. | [berkeley-alternates.hpp](../tests/berkeley-alternates.hpp), [vax.cpp](../tests/vax.cpp) |

## Later FreeBSD UFS1 disk and file behaviour

Compare ffs/fs.h, ufs/dinode.h, ufs/dir.h, ffs_alloc.c, ffs_balloc.c, ufs_bmap.c and newfs. The following rows are independent of fixed Berkeley groups.

| ID | Evidence | Required behaviour | Audit result and remaining boundary | Code or test |
|---|---|---|---|---|
| F-01 | Native | Little-endian format and exchange | FreeBSD checks, mounts and edits provider media. A native newfs -O 1 volume is read, changed and returned. | [freebsd-vm.sh](../tests/freebsd-vm.sh), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| F-02 | Tested | Big-endian format and exchange | Tests exercise both byte orders and use an independent reader. No matching big-endian original kernel return boot. | [test_contract.cpp](../tests/test_contract.cpp), [native-release.yml](../.github/workflows/native-release.yml) |
| F-03 | Tested | UFS1 identity | Distinguish magic and byte order and reject UFS2 as a different format. | [volume.hpp](../src/volume.hpp), [test_contract.cpp](../tests/test_contract.cpp) |
| F-04 | Native | Multiple groups and summaries | Check newfs maps and native cluster summaries and publish consistent alternate copies after edits. | [newfs-edit.cpp](../tests/newfs-edit.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| F-05 | Tested | Format size boundary | Use anonymous sparse space at 2147483647 × 8192 bytes. The next fragment must be refused before writing. | [limits.cpp](../tests/limits.cpp) |
| F-06 | Partial | Arbitrary newfs geometry | Editing requires recognised offsets, modern entries, 60-byte short links and compatible flags. Unsupported skew and other layouts are outside the write profile. | [volume.hpp](../src/volume.hpp), [writer.hpp](../src/writer.hpp) |
| F-07 | Partial | Space and placement policy | Place directories using depth, parent links, per-group counts and tuning hints. Test block locality, fragment allocation, exhausted inode groups, fallback and reuse across four groups and both byte orders. Full optimisation, concurrent allocation and kernel clustering remain open. | [placement.hpp](../src/placement.hpp), [writer.hpp](../src/writer.hpp), [freebsd-placement.hpp](../tests/freebsd-placement.hpp) |
| F-08 | Native | Directory records and hard links | The FreeBSD reader verifies nested data, symbolic targets and two names for the same inode. | [freebsd-vm.sh](../tests/freebsd-vm.sh) |
| F-09 | Native | Inline and external symlinks | Resolve both short and long links through the FreeBSD kernel. The provider exposes their bytes through readlink. | [freebsd-vm.sh](../tests/freebsd-vm.sh) |
| F-10 | Native | Indirect and sparse files | Native recheck reads provider changes on multi-group media through triple indirection and holes. | [newfs-edit.cpp](../tests/newfs-edit.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| F-11 | Partial | Capacity and truncation | Bound directories at 2147483136 bytes and links at 65500. Full native saturation and every short write case remain unqualified. | [writer.hpp](../src/writer.hpp), [limits.cpp](../tests/limits.cpp) |
| F-12 | Tested | Metadata update | Exchange owner, group, modes and access, modification and change times with selected-field masks. | [test_contract.cpp](../tests/test_contract.cpp), [writer.hpp](../src/writer.hpp) |
| F-13 | Tested | Timestamp extremes | Round-trip unsigned seconds through 4294967295 and up to 999999999 nanoseconds. Explicit negative or overflowing values are rejected. Host edits update both words. Explicit FreeBSD compatibility repair normalizes future seconds while preserving nanoseconds. Berkeley signed seconds are separate. | [writer.hpp](../src/writer.hpp), [flags-time.hpp](../tests/flags-time.hpp), [softupdates.cpp](../tests/softupdates.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| F-14 | Partial | Inode flags | Accept the FreeBSD UFS user flag mask, protect immutable, append-only and no-unlink entries during opt-in rename replacement, and permit privileged attributes-only changes under a trusted host privilege and securelevel assertion. Test positive securelevel, journal and snapshot restrictions. The offline provider cannot query live jail credentials. | [writer.hpp](../src/writer.hpp), [flags-time.hpp](../tests/flags-time.hpp), [softupdates.cpp](../tests/softupdates.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| F-15 | Tested | Special file identity | Create FIFO, socket and device records. Preserve device number bits within the checked encoding. | [attributes.cpp](../tests/attributes.cpp), [writer.hpp](../src/writer.hpp) |
| F-16 | Partial | Tuning and labels | FreeBSD labels and selected format flags are supported. Berkeley primary and all-copy tuning matches the two original tunefs utilities byte for byte. FreeBSD tunefs read the provider’s -m, -e, -o, -f and -s values. Change soft updates and TRIM with -n and -t semantics. Verify with FreeBSD tunefs and fsck_ffs. Primary and alternate writes have cold retry tests. Other tunefs feature conversions remain open. | [provider.cpp](../src/provider.cpp), [tunefs.hpp](../src/tunefs.hpp), [tunefs.hpp](../tests/tunefs.hpp), [FreeBSD tuning](../tests/freebsd-tuning.hpp), [berkeley.sh](../tests/berkeley.sh) |
| F-17 | Partial | Quota files and limits | FreeBSD checked charges and limits for both builds. Read and change limits, account for snapshots and exercise sparse rows beyond 4 GB in both byte orders and database formats. Restore oldest, middle and newest views with quotas, recompute projected charges and retry across six flush interruptions. Compare restored root charges against a separate FreeBSD tree walk. Live kernel policy and arbitrary crash states remain open. | [charges](../src/quotas.hpp), [sparse files](../src/sparse_quotas.hpp), [limit changes](../src/freebsd_quota.hpp), [tests](../tests/quotas.hpp), [FreeBSD](../tests/freebsd-quota.c) |
| F-18 | Partial | Growth in place | FreeBSD formatted 64 MB. Both builds grew that volume to 96 MB. FreeBSD allocated 70 MB and rechecked the filesystem. Exercise summary expansion at 257 groups, root relocation, quota preservation and conflicting copies through 13 flush interruptions on six layouts. Arbitrary indirect conflicts, moving the summary start and growth with snapshots remain unsupported. | [summary test](../tests/summary-growth.hpp), [growth.hpp](../src/growth.hpp), [resize.hpp](../tests/resize.hpp), [newfs-edit.cpp](../tests/newfs-edit.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| F-19 | Partial | Other vendor variants | Exercise newfs, kernel edits, fsck_ffs, native remount and cold provider reads of links and indirect data on NetBSD 10.2 amd64 and sparc64 and OpenBSD 7.8 amd64. Format and edit both layouts with 16 KB blocks, 4 KB fragments and complete 16 MB groups. Return both native and provider images from each build for kernel checks and updates. Other geometries, dirty recovery and SunOS remain open. | [formatter](../src/writer.hpp), [Native guests](../tests/ffs-guest.sh), [return](../tests/ffs-return.cpp), [reader](../src/volume.hpp) |

## FreeBSD metadata and access control

Compare ufs_extattr.c, ufs_acl.c and the native ACL and extattr interfaces. Data interchange and authorisation are distinct.

| ID | Evidence | Required behaviour | Audit result and remaining boundary | Code or test |
|---|---|---|---|---|
| A-01 | Tested | Version 3 attribute storage | Read and update per-inode user and system slots with generation checking. Protect the backing namespace. | [attributes.cpp](../tests/attributes.cpp), [attributes.hpp](../src/attributes.hpp) |
| A-02 | Partial | Attribute management | Resize the native slot stride through 65536 bytes, preserve live generations, reject lossy shrinks and remove attributes independently of zero-length writes. Online kernel enablement and other extattrctl modes remain open. | [attributes.hpp](../src/attributes.hpp), [attribute-admin.hpp](../tests/attribute-admin.hpp) |
| A-03 | Tested | POSIX access ACLs | Use the oldacl layout. Validate mask, named principals and permission bits and keep mode consistent. | [attributes.cpp](../tests/attributes.cpp) |
| A-04 | Tested | POSIX default ACLs | Inherit directory defaults and distinguish disabled and conflicting ACL feature bits. | [attributes.cpp](../tests/attributes.cpp) |
| A-05 | Native | NFSv4 ACL interchange | Guest checks ordered access entries, mode synthesis and child inheritance on enabled media. | [freebsd-nfs4.c](../tests/freebsd-nfs4.c), [freebsd-vm.sh](../tests/freebsd-vm.sh) |
| A-06 | Partial | NFSv4 limits and policy | Read up to 254 entries and set up to 124. The set ceiling follows FreeBSD ufs_acl.c. Ordered permissions and inherited-only entries are handled. Alternate inheritance policies and full kernel checks remain unverified. | [nfs4.hpp](../src/nfs4.hpp), [nfs4.cpp](../tests/nfs4.cpp) |
| A-07 | Partial | Host identity and authorisation | Bind a caller and groups on Berkeley or FreeBSD. Test POSIX masks, ordered NFSv4 decisions, traversal, sticky directories and inheritance of ownership. Live credential changes, privilege overrides and complete kernel equivalence remain open. | [credentials.hpp](../src/credentials.hpp), [provider.cpp](../src/provider.cpp), [credentials.hpp](../tests/credentials.hpp), [FreeBSD access](../tests/freebsd-access.hpp) |

## Soft updates, journal and maintenance

Compare ffs_softdep.c, the journal structures in fs.h, sbin/fsck_ffs/suj.c and the native checker phases. A successful offline repair does not establish online ordering under a running kernel.

| ID | Evidence | Required behaviour | Audit result and remaining boundary | Code or test |
|---|---|---|---|---|
| J-01 | Native | Soft updates format | FreeBSD exercises enabled images. Preserve the feature bit when editing a clean unmounted volume. | [freebsd-vm.sh](../tests/freebsd-vm.sh), [softupdates.cpp](../tests/softupdates.cpp) |
| J-02 | Native | SUJ format | Preserve the hidden journal file and allow kernel activation on the next clean mount. | [freebsd-vm.sh](../tests/freebsd-vm.sh), [journal.cpp](../tests/journal.cpp) |
| J-03 | Tested | Journal identification | Validate the journal inode, mount epoch and protected allocation before accepting repair. | [journal.cpp](../tests/journal.cpp), [suj.hpp](../src/suj.hpp) |
| J-04 | Tested | Segment sequence | Scan complete sectors through physical wrap. Stop on a gap and reject duplicated or conflicting active segments. | [journal.cpp](../tests/journal.cpp), [suj.hpp](../src/suj.hpp) |
| J-05 | Tested | Block and fragment records | Recover bounded sector count errors and unreferenced fragments. Later allocations override stale release records. | [suj.hpp](../src/suj.hpp), [journal.cpp](../tests/journal.cpp) |
| J-06 | Tested | Detached indirect trees | Follow final FREEBLK pointers after range and ownership checks. Avoid treating an unwritten allocation as an indirect tree. | [journal.cpp](../tests/journal.cpp) |
| J-07 | Tested | Link removal and unreferenced inodes | Use orphan evidence or a final reference record. Protect remaining hard links, inline links and encoded devices. | [suj.hpp](../src/suj.hpp), [journal.cpp](../tests/journal.cpp) |
| J-08 | Tested | Directory removal | Require unambiguous parent, dot and dotdot evidence. Match remaining children to their own records. | [suj.hpp](../src/suj.hpp), [journal.cpp](../tests/journal.cpp) |
| J-09 | Tested | Truncate after a crash | Bound replay at the smallest outstanding target and stage pointer changes. Check zero fill after re-extension. | [journal.cpp](../tests/journal.cpp) |
| J-10 | Partial | Incomplete and conflicting logs | No general repair when the oldest live segment has disappeared, ownership cannot be established or a directory cycle remains. | [suj.hpp](../src/suj.hpp) |
| J-11 | Partial | Unjournalled soft updates recovery | Decrement links and reconcile exactly accounted pending frees. Link deficits and unexplained allocations remain locked. | [softupdates.cpp](../tests/softupdates.cpp) |
| J-12 | Partial | Full native crash matrix | Native clean exchange and simulated interruptions do not cover every crash of the running FreeBSD dependency queue. | [journal.cpp](../tests/journal.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| J-13 | Partial | Non-SUJ dirty media | Repair covers known interrupted operations. The full FreeBSD checker, including general duplicate and directory salvage, is absent. | [writer.hpp](../src/writer.hpp) |
| J-14 | Tested | Scrub and free-range discard | Scan the partition for I/O failures. Validate free extents and honour explicit discard requests. No file payload checksum is implied. | [maintenance.hpp](../tests/maintenance.hpp) |
| J-15 | Tested | Relocation and retry | Verify the replacement data before retiring old blocks. Test both policies, sparse ownership and interrupted barriers. | [test_contract.cpp](../tests/test_contract.cpp) |

## FreeBSD snapshots

Compare ffs_snapshot.c, the on-disk snapshot list and mksnap_ffs. Physical saved blocks, shared live blocks and holes are distinct.

| ID | Evidence | Required behaviour | Audit result and remaining boundary | Code or test |
|---|---|---|---|---|
| S-01 | Native | Discover and read kernel snapshots | Read the unchanged and overwritten portions of FreeBSD-created snapshots and return the images. | [snapshot.cpp](../tests/snapshot.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| S-02 | Native | Produce kernel-readable snapshots | Store the native list, indirect pages, allocation maps and saved blocks. Check the saved view in FreeBSD. | [snapshot-cycle.cpp](../tests/snapshot-cycle.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| S-03 | Tested | Twenty slots and removals | Exercise the slot limit and non-creation-order deletion. Earlier views exclude older snapshot storage. | [snapshot-many.cpp](../tests/snapshot-many.cpp) |
| S-04 | Native | Shared data across generations | Preserve an older and a newer native view across live edits. Verify the data from the guest. | [snapshot-group.cpp](../tests/snapshot-group.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| S-05 | Native | Explicit restore | Restore a selected kernel snapshot and recheck the resulting live filesystem with FreeBSD. | [kernel-restore.cpp](../tests/kernel-restore.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| S-06 | Native | Journal and snapshot | Rebuild the protected empty journal when restoring a saved SUJ view and return it for a native mount. | [suj-snapshot.cpp](../tests/suj-snapshot.cpp), [freebsd-recheck.sh](../tests/freebsd-recheck.sh) |
| S-07 | Tested | Interrupted restore | Retain source pages through publication and retry the same selection after six barriers and five transfer failures on kernel snapshots. | [kernel-restore.cpp](../tests/kernel-restore.cpp) |
| S-08 | Tested | Final superblock recovery | Revalidate copies and rebuilt state after retiring the retained sector. Require an explicit repair for this state. | [test_contract.cpp](../tests/test_contract.cpp) |
| S-09 | Partial | Allocation and low-space behaviour | Eager copies can require more space than kernel copy-on-write. Near-full creation, arbitrary locations and lazy sharing parity remain open. | [snapshots.hpp](../src/snapshots.hpp) |
| S-10 | Partial | Live snapshot concurrency | Offline exclusive operations cannot demonstrate native concurrent writer and unlink semantics. | [snapshots.hpp](../src/snapshots.hpp) |

## Boot and limits of operating-system qualification

The VAX disklabel and host GPT are outside the UFS1 partition. Retaining them, booting an existing root, and initialising a new bootable operating system are separate tests.

| ID | Evidence | Required behaviour | Audit result and remaining boundary | Code or test |
|---|---|---|---|---|
| H-01 | Native | VAX boot path | Boot original 4.2BSD and 4.3BSD roots, verify their contents after provider changes and require native checks on both partitions. | [vax.py](../tests/vax.py), [vax.cpp](../tests/vax.cpp) |
| H-02 | Tested | EFI file access | Boot the EFI test payload and kernel through the same module in QEMU and OVMF. | [uefi.sh](../tests/uefi.sh) |
| H-03 | Open | Physical firmware and installed root | No physical firmware qualification or complete new native root installation through this driver. | [uefi.sh](../tests/uefi.sh) |
| H-04 | Tested | Partition isolation | Test partition bounds and GPT publication separately from the original filesystem layout. | [gpt.hpp](../src/gpt.hpp), [test_contract.cpp](../tests/test_contract.cpp) |
| H-05 | Partial | Open files and kernel services | Open inode and directory tokens, positioned I/O, last-link retention, replacement, cancelled close, sync and stale token tests. The kernel locking model, text-busy state, live pipes and coherent mapped I/O remain unverified. | [handles.hpp](../src/handles.hpp), [handles.hpp](../tests/handles.hpp), [vax.cpp](../tests/vax.cpp) |

## Reproducing the assessment

Run `make check` and `make PROFILE=aggressive check` in separate build trees. The [release workflow](../.github/workflows/native-release.yml) records the guest jobs, input production, return checks and package comparison. Use its checkout SHA and job logs together. The [ledger check](../tests/check-audit.sh) verifies unique IDs, row counts, classifications and local evidence paths. It cannot establish semantic conformance.

The production [Makefile](../Makefile) compiles freestanding C++20 using repository headers and compiler intrinsics. The [ELF check](../tests/check-single-driver.sh) inspects the single provider. [Package checks](../tests/packages.sh) exercise both profiles. The [release installer](../packaging/bootstrap.in) carries source and a digest. Its build is compared byte-for-byte with the native DEB while Git and download commands are blocked. These checks are outside the feature counts. Building needs the toolchain. Packaging and installation need the local shell and packaging utilities. Emulators, guest systems and reference tools are test equipment only.

For each unresolved row retain the native input, expected bytes or behaviour, the observed failure and a minimal reproducer. Promote it only after both media origins, clean reopen and the applicable native consistency check succeed. A supported refusal protects the disk but does not implement the missing operation.
