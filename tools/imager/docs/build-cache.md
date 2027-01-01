# Repeated builds

A local image build and a local Pi update build can share the signed PectinMetal bundle. The first build compiles everything from the checkout. On subsequent builds look for `Verified cached PectinMetal` in the log. To force a fresh compile without reading or replacing the bundle, run

```sh
python -B pectin-imager build-image --no-build-cache
```

The same switch works with `build-update` on compatible sources. The GUI uses the cache automatically for local source. Selecting a custom GitHub revision bypasses this cache in both interfaces.

## Workspace and cleanup

Run these commands from `tools/imager`. Use `python3` on Ubuntu or `python3.13` on macOS.

```sh
python -B pectin-imager config show
python -B pectin-imager cache list
python -B pectin-imager cache clean volumes
```

The last command previews verified volumes eligible for removal. Add `--apply` only after reviewing the list and stopping any builds. The next image build will need those volumes again. To move future full IPSW downloads, run `python -B pectin-imager config set download-dir build/ipsw` or choose **App Options → Tools and storage → Edit**.

| Workspace folder | Contents |
| --- | --- |
| `downloads/` | Optional full IPSW, about 25.6 GB |
| `cache/` | Verified components, extracted volumes, firmware and source archives |
| `tools/`, `packages/` | Installed toolchain and downloaded packages |
| `compiled/` | Verified Metal bundle for repeat builds |
| `tmp/`, `logs/` | Per-job files and diagnostic logs |
| `output/` | Images, updates and checksums |

[Image preflight](../engine/filesystem/builder.py) budgets 30 GiB for missing volumes, 18 GiB for scratch space and 17 GiB for output. It adds reservations on the same filesystem. A Windows run with 75.3 GB free ran out of space during readback. Budget **100 GB free** for the first image and another 26 GB to keep the full IPSW. Allow room for the previous archive during a rebuild and a private sparse file during [flash preparation](flashing.md#checks-and-limitations). Copying a sparse file can allocate its entire logical size.

On Windows, check **Size on disk** for the space a raw image occupies. Its **Size** is the capacity required on the destination. During raw export, Imager asks [NTFS for allocated ranges](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ni-winioctl-fsctl_query_allocated_ranges) and includes every hole as zeros in the full SHA-256. It still reads the allocated data and rejects mismatches. If verification fails, check the path and free space in the build log before retrying. The image and checksum appear in the output folder only after verification. Flashing uses [one unpacking pass](flashing.md#checks-and-limitations) and checks written ranges on the device.

## What gets reused

| Data | Lifetime |
| --- | --- |
| Apple inputs, Mesa and LLVM archives, firmware and tool downloads | Existing download cache and input checks. `cache list` and `cache clean` refer to these inputs. |
| Metal executable, Info.plist, resource seal and notices | One uncompressed ZIP per host OS and CPU in `<workspace>/compiled/`. The default workspace is `tools/imager/build/`. |
| Kernel, kernel drivers and update archive | Rebuilt and verified on every update. |
| TF-A, BOOT, APFS, GPT, disk image and checksums | Created for each new image. A Pi update does not build a disk image. |
| Extracted SDK, compiler objects, temporary sources and generated headers | Private job directories, removed on exit. |

The boot cache for a checkout that needs the additional Mac17,7 kernelcache is `boot-26B131-mac17-7.zip`. Earlier revisions use `boot.zip`. Leave both in place when switching between these revisions. Their contents are checked against the Apple manifest.

## Invalidation and trust

[The key](../engine/toolchain/metal_cache.py) hashes the staged graphics inputs, including the complete driver tree, relevant runtime and platform files, WebKit pins, notices, the root `Makefile`, `tools/prepare/sources.py`, build scripts, toolchain locks, profile and host tool identities. It includes the SDK path and build on macOS. A changed key causes a full Metal build. A change confined to kernel translation code can reuse Metal. A change in any driver currently invalidates it, even if unrelated to graphics. This conservative choice avoids overlooking shared ABI headers.

The worker locks the directory and publishes a replacement atomically after the kernel and Metal checks. A hit rechecks the four files, SHA-256, link dependencies, exports and signatures. The new kernel still has to match the Metal CDHashes and the complete expected signature table. A failed integrity check stops the build. Keep this cache private and under your control. Checksums detect accidental damage. Anyone able to replace an entire local cache can also replace its manifest. Never import archives into this folder.

To reset the cache, close active builds and remove only your workspace's `compiled/metal-<platform>-<architecture>.zip`. Keep downloads and outputs. For changes to host libraries outside the pinned tooling, use a clean comparison or reset the bundle. A separate `PECTIN_HOME` gives each checkout its own workspace.

## Windows measurement

Two consecutive `build-update` runs from `d3d8138` used Windows x64, CPython 3.13.17, Clang 23.1.8 and the same verified 26B131 inputs and installed tools. The first started with an empty `compiled/` directory. Each command wrote a new archive.

| Run | Elapsed | Update bytes | Cache bytes after build |
| --- | ---: | ---: | ---: |
| Compile and populate the cache | 340.12 s | 49,444,777 | 78,682,474 |
| Verify and reuse Metal | 52.27 s | 49,444,777 | 78,682,474 |

The second run took 84.6% less time in this pair of measurements. It skipped the two Mesa builds (427 and 429 Ninja steps). Both runs checked 18,897 signature records. Download, tool installation and image creation are outside these timings.

Compare the extracted bundle when testing reuse. All four Metal files matched byte for byte. The update archives had different SHA-256 digests because [the boot packer](../../../kernel/pack.py) generates a fresh 256-byte device-tree seed. Only that field in the kernel and the corresponding checksums in `SHA256SUMS` and `update.json` differed. Keep each archive with its own checksum.
