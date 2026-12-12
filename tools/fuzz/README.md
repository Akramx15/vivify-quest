# Fuzzing

libFuzzer targets for every parser that reads bytes the mod did not write:
map zips, PC asset bundles, DXBC shader programs, texture blocks, serialized
files, and the download URLs the bundle repository and BeatSaver answer with.
Each target runs under AddressSanitizer and UndefinedBehaviorSanitizer.

| Target | Entry point | Also checks |
|---|---|---|
| `fuzz_zip` | `Vivify::ExtractZip` | nothing is written outside the destination, no symlink is created |
| `fuzz_bundle` | `BundleConvert::ConvertToAndroid`, `ScanShaders` | |
| `fuzz_serialized` | `SerializedFileParse::InspectSerializedFile`, `Lz4DecodeBlock` | |
| `fuzz_dxbc` | `Dxbc::TranslateDxbcToGlsl` | |
| `fuzz_tex` | `TextureDecode::DecodeToRgba32` (hostile width, height, mip count) | |
| `fuzz_netpolicy` | `NetPolicy::IsAllowedDownloadUrl`, `PickBeatSaverDownload` | whatever is accepted or picked is https with a plain host; picked keys are letters and digits |

```bash
tools/fuzz/run.sh            # every target, 60 s each
tools/fuzz/run.sh 600 bundle # one target, 10 minutes
```

Needs `clang++` (with libFuzzer), zlib headers and Python 3. Work files and
crashes go to `tools/fuzz/work/`, which git ignores.

A crash is fixed like any bug, then kept: copy the input into the module's
test suite as a fixture (`tools/dxbc/fixtures/`, `tools/bundleconvert/fixtures/`)
so the host tests replay it on every push. Both fixtures there came from this.

The bundle target's memory limits sit above the converter's own 2 GiB ceiling:
an LZMA bundle has no ratio bound, so a small file may legitimately ask for that
much. Lowering the ceiling is a product decision (the largest real Vivify
bundles), not something the fuzzer can settle.
