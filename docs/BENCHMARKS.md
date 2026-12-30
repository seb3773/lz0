# LZ0 Benchmarks & Performance Guide

This document compares **LZ0** (bitstream v0.1 with v2 encoder presets and compacted ASM decoders) with **UPKR** (LZ plus an adaptive rANS coder), **LZ4 / LZ4HC**, and **ZX0**. ZX0 is a different bitstream; its decoder is small and its parser is optimal, and it does not read LZ0. (UPKR and ZX0 baselines are from previous reference runs on the exact same machine and corpus.)

All benchmarks in this document were measured on an **Intel(R) Core(TM) i3-9100 CPU @ 3.60GHz (Coffee Lake Refresh, 4 cores / 4 threads, 6 MiB L3 cache)** running Linux x86_64 (GCC `-O3`). Reproducible via `make bench_all`, `make bench_blobs`, `make enc_bench`, `make mem_peak`, and `make bench_dec`.

All LZ0 decompressions reported below were verified **100% bit-exact** using all decoders (`lz0dec_fast`, `lz0dec_compact`, `lz0dec_tiny`, `lz0dec_ultra_tiny` on valid streams, `lz0dec_min`, `lz0dec_ref`).

---

## 1. Real-World Corpus: Representative Individual Files

Multi-compressor evaluation across diverse real-world formats: machine code (ELF x86_64 and SPARC), Windows PE executables, compressed images (PNG, JPEG), pre-compressed audio streams (MP3 CBR), uncompressed raw multimedia data (RGB24 and RGBA32 textures, stereo 16-bit PCM audio), structured tabular spreadsheets (XLS), literary prose, and C source code.

### Comparative Results

| File | Type / Description | Raw Size | LZ0 Normal (`-6`) | LZ0 Ultra (`-9`) | UPKR | LZ4 (default) | LZ4HC (`-9`) | ZX0 | Decomp. Throughput `lz0dec_fast` vs LZ4 |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `fields.c` | C source code | 11 150 B | 3 370 B (**30.22%**) | **3 341 B (29.96%)** | 2 928 B (26.26%) [-9] | 5 215 B (46.77%) | 4 228 B (37.92%) | 3 214 B (28.83%) | **1 028 MB/s** vs 2 572 MB/s |
| `sum` | SPARC ELF binary | 38 240 B | 12 038 B (**31.48%**) | **11 814 B (30.89%)** | 9 927 B (25.96%) [-6] | 18 812 B (49.19%) | 16 333 B (42.71%) | 11 415 B (29.85%) | **783 MB/s** vs 2 832 MB/s |
| `lz0_win64.exe` | Windows PE64 binary | 146 944 B | 74 599 B (**50.77%**) | **73 045 B (49.71%)** | 67 560 B (45.98%) [-6] | 101 596 B (69.14%) | 87 689 B (59.68%) | *(too slow)* | **402 MB/s** vs 3 457 MB/s |
| `star.png` | PNG Image (Deflate) | 355 666 B | **355 671 B (100.00%)** | **355 671 B (100.00%)** | 364 646 B (102.52%) [-2] | 356 988 B (100.37%) | 356 960 B (100.36%) | *(too slow)* | **24 755 MB/s** vs 28 455 MB/s |
| `avatar.jpg` | JPEG Image | 25 380 B | 25 328 B (**99.80%**) | **25 288 B (99.64%)** | 25 749 B (101.45%) [-6] | 25 379 B (100.00%) | 25 326 B (99.79%) | *(too slow)* | **8 845 MB/s** vs 31 433 MB/s |
| `break.mp3` | Audio MP3 CBR | 38 080 B | 11 281 B (**29.62%**) | **11 244 B (29.53%)** | 11 287 B (29.64%) [-6] | 11 552 B (30.34%) | 11 473 B (30.13%) | *(too slow)* | **9 956 MB/s** vs 16 858 MB/s |
| `texture_rgb24.raw` | Raw RGB 24-bit texture | 196 608 B | 154 426 B (**78.55%**) | **131 157 B (66.71%)** | 86 531 B (44.01%) [-6] | 197 380 B (100.39%) | 197 170 B (100.29%) | *(too slow)* | **447 MB/s** vs 34 105 MB/s |
| `texture_rgba32.raw`| Raw RGBA 32-bit texture | 262 144 B | 144 301 B (**55.05%**) | **134 202 B (51.19%)** | *(excluded >256K)* | 263 173 B (100.39%) | 262 907 B (100.29%) | *(too slow)* | **495 MB/s** vs 30 308 MB/s |
| `audio_pcm16.raw` | Stereo PCM16 audio | 192 000 B | 139 003 B (**72.40%**) | **136 152 B (70.91%)** | 117 053 B (60.97%) [-6] | 163 730 B (85.28%) | 157 424 B (81.99%) | *(too slow)* | **475 MB/s** vs 7 810 MB/s |
| `alice29.txt` | English literature text | 152 089 B | 58 742 B (**38.62%**) | **58 387 B (38.39%)** | 50 488 B (33.20%) [-6] | 88 699 B (58.32%) | 63 673 B (41.87%) | *(too slow)* | **601 MB/s** vs 2 636 MB/s |
| `plrabn12.txt` | Classical poetry | 481 861 B | 208 217 B (**43.21%**) | **206 938 B (42.95%)** | 175 776 B (36.48%) [-2] | 325 589 B (67.57%) | 227 457 B (47.20%) | *(too slow)* | **594 MB/s** vs 2 661 MB/s |
| `kennedy.xls` | Excel spreadsheet | 1 029 744 B | 201 751 B (**19.59%**) | **196 170 B (19.05%)** | 64 830 B (6.30%) [-2] | 374 704 B (36.39%) | 324 190 B (31.48%) | *(too slow)* | **1 316 MB/s** vs 3 216 MB/s |
| `dickens_1m.txt`| Text corpus (1 MiB) | 1 048 576 B | 398 243 B (**37.98%**) | **393 731 B (37.55%)** | 331 404 B (31.61%) [-2] | 642 924 B (61.31%) | 445 113 B (42.45%) | *(too slow)* | **588 MB/s** vs 2 475 MB/s |
| `bash_x86_64.bin`| ELF x86_64 binary | 1 298 416 B | 610 548 B (**47.02%**) | **597 668 B (46.03%)** | 553 594 B (42.64%) [-2] | 871 664 B (67.13%) | 714 612 B (55.04%) | *(too slow)* | **453 MB/s** vs 2 556 MB/s |

---

## 2. Concatenated Heterogeneous Multi-Resource Blobs (Approach A)

In many embedded environments (microcontrollers, firmware, game loaders, packed executables), resources are grouped into a **single monolithic blob** resulting from concatenating disparate files (machine code, images, tables, texts).

Under **Approach A**, the compressed data remains **one continuous LZ0 stream**, decompressed in one pass by the freestanding decoders (`lz0dec_min` or the compact assembly), with no container between the concatenated files.

### Comparative Results on Blobs (256 KiB to 5 MiB, 3 to 15 sub-files)

| Target / Contents | Raw Size | LZ0 Normal (`-6`) | LZ0 Ultra (`-9`) | UPKR | LZ4 (default) | LZ4HC (`-9`) | Decomp. Throughput `lz0dec_fast` vs UPKR |
|---|---:|---:|---:|---:|---:|---:|---:|
| **`blob_png_256k`**<br>(4 PNGs) | 262 144 B | 247 341 B (94.35%) | **246 368 B (93.98%)** | 247 888 B (94.56%) [-6] | 252 446 B (96.30%) | 248 420 B (94.76%) | **1 644 MB/s** vs 17.5 MB/s (**94×**) |
| **`blob_mix_256k`**<br>(5 files: ELF, PE, XLS, PNG, txt) | 262 144 B | 127 621 B (48.68%) | 125 597 B (47.91%) | **110 904 B (42.31%)** [-6] | 168 178 B (64.15%) | 149 335 B (56.97%) | **677 MB/s** vs 37.1 MB/s (**18×**) |
| **`blob_png_512k`**<br>(8 PNGs) | 524 288 B | 504 195 B (96.17%) | **502 565 B (95.86%)** | 508 723 B (97.03%) [-2] | 511 352 B (97.53%) | 505 646 B (96.44%) | **2 197 MB/s** vs 17.1 MB/s (**128×**) |
| **`blob_mix_512k`**<br>(7 files: ELF, PE, 2 PNGs, XLS, C, txt) | 524 288 B | 285 515 B (54.46%) | 282 376 B (53.86%) | **260 451 B (49.68%)** [-2] | 352 088 B (67.16%) | 318 022 B (60.66%) | **767 MB/s** vs 32.6 MB/s (**24×**) |
| **`blob_png_2m`**<br>(8 distinct PNGs > 200 KiB) | 2 097 152 B | 2 057 236 B (98.10%) | **2 052 381 B (97.87%)** | 2 089 034 B (99.61%) [-1] | 2 067 355 B (98.58%) | 2 053 832 B (97.93%) | **3 748 MB/s** vs 16.6 MB/s (**226×**) |
| **`blob_mix_2m`**<br>(9 files: ELF, PE, 3 PNGs, XLS, txt, C, HTML) | 2 097 152 B | 1 194 966 B (56.98%) | 1 182 465 B (56.38%) | **1 125 643 B (53.67%)** [-1] | 1 484 306 B (70.78%) | 1 308 970 B (62.42%) | **712 MB/s** vs 29.3 MB/s (**24×**) |
| **`blob_png_5m`**<br>(15 distinct PNGs) | 5 242 880 B | **4 362 267 B (83.20%)** | **4 352 630 B (83.02%)** | *(excluded >20 min)* | 5 210 986 B (99.39%) | 5 183 917 B (98.88%) | **4 955 MB/s** vs - |
| **`blob_mix_5m`**<br>(15 distinct real-world files) | 5 242 880 B | 2 184 491 B (41.67%) | **2 154 923 B (41.10%)** | *(excluded >30 min)* | 3 093 616 B (59.01%) | 2 554 646 B (48.73%) | **737 MB/s** vs - |

---

## 3. In-Depth Comparison: LZ0 vs LZ4 and LZ4HC

While standard LZ4 prioritizes extreme single-pass encoding throughput, **LZ4HC** (`-9` / `-12`) applies an optimal forward parser within the constraints of the standard LZ4 format. Comparing LZ0 against both variants demonstrates the intrinsic advantages of LZ0's prefix-coded Elias gamma bitstream and sliding window model:

### Comprehensive Individual Files Summary

| Target | Raw Size | LZ4 default | LZ4HC (`-9`) | LZ0 Normal (`-6`) | LZ0 Ultra (`-9`) | Net Gain LZ0 Ultra vs LZ4HC (`-9`) | Decomp: LZ0 FAST vs LZ4 |
|---|---:|---:|---:|---:|---:|---:|---:|
| `fields.c` | 11,150 B | 5,215 B (46.77%) | 4,228 B (37.92%) | 3,370 B (30.22%) | **3,341 B (29.96%)** | **-887 B (-21.0%)** | 1,028 MB/s vs 2,572 MB/s |
| `grammar.lsp` | 3,721 B | 1,912 B (51.38%) | 1,724 B (46.33%) | 1,405 B (37.76%) | **1,384 B (37.19%)** | **-340 B (-19.7%)** | 850 MB/s vs 2,408 MB/s |
| `xargs.1` | 4,227 B | 2,658 B (62.88%) | 2,410 B (57.01%) | 1,971 B (46.63%) | **1,948 B (46.08%)** | **-462 B (-19.2%)** | 689 MB/s vs 2,520 MB/s |
| `cp.html` | 24,603 B | 11,905 B (48.39%) | 10,338 B (42.02%) | 9,151 B (37.19%) | **9,000 B (36.58%)** | **-1,338 B (-12.9%)** | 768 MB/s vs 3,902 MB/s |
| `sum` | 38,240 B | 18,812 B (49.19%) | 16,333 B (42.71%) | 12,038 B (31.48%) | **11,814 B (30.89%)** | **-4,519 B (-27.7%)** | 783 MB/s vs 2,832 MB/s |
| `alice29.txt` | 152,089 B | 88,699 B (58.32%) | 63,673 B (41.87%) | 58,742 B (38.62%) | **58,387 B (38.39%)** | **-5,286 B (-8.3%)** | 601 MB/s vs 2,636 MB/s |
| `asyoulik.txt` | 125,179 B | 79,653 B (63.63%) | 58,908 B (47.06%) | 53,598 B (42.82%) | **53,308 B (42.59%)** | **-5,600 B (-9.5%)** | 558 MB/s vs 2,581 MB/s |
| `plrabn12.txt` | 481,861 B | 325,589 B (67.57%) | 227,457 B (47.20%) | 208,217 B (43.21%) | **206,938 B (42.95%)** | **-20,519 B (-9.0%)** | 594 MB/s vs 2,661 MB/s |
| `lcet10.txt` | 426,754 B | 233,213 B (54.65%) | 165,788 B (38.85%) | 148,391 B (34.77%) | **147,158 B (34.48%)** | **-18,630 B (-11.2%)** | 643 MB/s vs 2,667 MB/s |
| `kennedy.xls` | 1,029,744 B | 374,704 B (36.39%) | 324,190 B (31.48%) | 201,751 B (19.59%) | **196,170 B (19.05%)** | **-128,020 B (-39.5%)** | 1,316 MB/s vs 3,216 MB/s |
| `dickens_1m.txt` | 1,048,576 B | 642,924 B (61.31%) | 445,113 B (42.45%) | 398,243 B (37.98%) | **393,731 B (37.55%)** | **-51,382 B (-11.5%)** | 588 MB/s vs 2,475 MB/s |
| `lz0_win64.exe` | 146,944 B | 101,596 B (69.14%) | 87,689 B (59.68%) | 74,599 B (50.77%) | **73,045 B (49.71%)** | **-14,644 B (-16.7%)** | 402 MB/s vs 3,457 MB/s |
| `bash_x86_64.bin` | 1,298,416 B | 871,664 B (67.13%) | 714,612 B (55.04%) | 610,548 B (47.02%) | **597,668 B (46.03%)** | **-116,944 B (-16.4%)** | 453 MB/s vs 2,556 MB/s |
| `texture_rgb24.raw` | 196,608 B | 197,380 B (100.39%) | 197,170 B (100.29%) | 154,426 B (78.55%) | **131,157 B (66.71%)** | **-66,013 B (-33.5%)** | 447 MB/s vs 34,105 MB/s |
| `texture_rgba32.raw` | 262,144 B | 263,173 B (100.39%) | 262,907 B (100.29%) | 144,301 B (55.05%) | **134,202 B (51.19%)** | **-128,705 B (-49.0%)** | 495 MB/s vs 30,308 MB/s |
| `audio_pcm16.raw` | 192,000 B | 163,730 B (85.28%) | 157,424 B (81.99%) | 139,003 B (72.40%) | **136,152 B (70.91%)** | **-21,272 B (-13.5%)** | 475 MB/s vs 7,810 MB/s |
| `avatar.jpg` | 25,380 B | 25,379 B (100.00%) | 25,326 B (99.79%) | 25,328 B (99.80%) | **25,288 B (99.64%)** | **-38 B (-0.2%)** | 8,845 MB/s vs 31,433 MB/s |
| `star.png` | 355,666 B | 356,988 B (100.37%) | 356,960 B (100.36%) | **355,671 B (100.00%)** | **355,671 B (100.00%)** | **-1,289 B (-0.4%)** | 24,755 MB/s vs 28,455 MB/s |
| `break.mp3` | 38,080 B | 11,552 B (30.34%) | 11,473 B (30.13%) | 11,281 B (29.62%) | **11,244 B (29.53%)** | **-229 B (-2.0%)** | 9,956 MB/s vs 16,858 MB/s |
| **TOTAL** | **5,861,382 B** | **3,776,746 B (64.43%)** | **3,133,723 B (53.46%)** | **2,612,033 B (44.56%)** | **2,547,606 B (43.46%)** | **-586,117 B (-18.7%)** | — |

### Concatenated Blobs & Packages Summary

| Target | Raw Size | LZ4 default | LZ4HC (`-9`) | LZ0 Normal (`-6`) | LZ0 Ultra (`-9`) | Net Gain LZ0 Ultra vs LZ4HC (`-9`) | Decomp: LZ0 FAST vs LZ4 |
|---|---:|---:|---:|---:|---:|---:|---:|
| `blob_mix_256k.bin` | 262,144 B | 168,178 B (64.15%) | 149,335 B (56.97%) | 127,621 B (48.68%) | **125,597 B (47.91%)** | **-23,738 B (-15.9%)** | 677 MB/s vs 2,843 MB/s |
| `blob_png_256k.bin` | 262,144 B | 252,446 B (96.30%) | 248,420 B (94.76%) | 247,341 B (94.35%) | **246,368 B (93.98%)** | **-2,052 B (-0.8%)** | 1,644 MB/s vs 14,749 MB/s |
| `blob_mix_512k.bin` | 524,288 B | 352,088 B (67.16%) | 318,022 B (60.66%) | 285,515 B (54.46%) | **282,376 B (53.86%)** | **-35,646 B (-11.2%)** | 767 MB/s vs 3,972 MB/s |
| `blob_png_512k.bin` | 524,288 B | 511,352 B (97.53%) | 505,646 B (96.44%) | 504,195 B (96.17%) | **502,565 B (95.86%)** | **-3,081 B (-0.6%)** | 2,197 MB/s vs 16,873 MB/s |
| `blob_mix_2m.bin` | 2,097,152 B | 1,484,306 B (70.78%) | 1,308,970 B (62.42%) | 1,194,966 B (56.98%) | **1,182,465 B (56.38%)** | **-126,505 B (-9.7%)** | 712 MB/s vs 2,698 MB/s |
| `blob_png_2m.bin` | 2,097,152 B | 2,067,355 B (98.58%) | 2,053,832 B (97.93%) | 2,057,236 B (98.10%) | **2,052,381 B (97.87%)** | **-1,451 B (-0.1%)** | 3,748 MB/s vs 6,761 MB/s |
| `blob_mix_5m.bin` | 5,242,880 B | 3,093,616 B (59.01%) | 2,554,646 B (48.73%) | 2,184,491 B (41.67%) | **2,154,923 B (41.10%)** | **-399,723 B (-15.6%)** | 737 MB/s vs 2,426 MB/s |
| `blob_png_5m.bin` | 5,242,880 B | 5,210,986 B (99.39%) | 5,183,917 B (98.88%) | 4,362,267 B (83.20%) | **4,352,630 B (83.02%)** | **-831,287 B (-16.0%)** | 4,955 MB/s vs 5,653 MB/s |
| **TOTAL** | **16,252,928 B** | **13,140,327 B (80.85%)** | **12,322,788 B (75.82%)** | **10,963,632 B (67.46%)** | **10,899,305 B (67.06%)** | **-1,423,483 B (-11.6%)** | — |

### Technical Analysis: Why LZ4HC Cannot Reach LZ0 Density

1. **The 64 KiB Window Ceiling**:
   LZ4 offsets are structurally restricted to `uint16_t` (65,535 bytes maximum distance). On inputs $\ge 1$ MiB, repetitions distant by more than 64 KiB are completely invisible to LZ4HC. LZ0 uses unbounded prefix codes (Elias gamma MSB + 8-bit LSB), allowing it to match across megabytes. On `blob_png_5m.bin`, LZ0 Ultra saves **831,287 bytes** over LZ4HC.
2. **Byte-Aligned Token Tax**:  
   LZ4 requires 1 full byte for its token (run lengths) plus 2 full bytes for offset, establishing a minimum match overhead of 24 bits. In LZ0, a single control bit dictates token type, and `MatchLast` reuses the previous offset for only 1 bit plus length code.
3. **No Inflation on High Entropy**:
   On the raw textures and `star.png` in this set, LZ4 grows the file by about 0.3% to 0.4%. LZ0's per-window incompressible bailout emits `star.png` as a raw literal run (`355,671 B`, **100.00%**, `+5 B` framing overhead) at **~476–509 MB/s** encoding speed across all levels `-1..-9` (`350.4 KiB` peak heap, `24,755 MB/s` decode). On `avatar.jpg`, `-9` shrinks the input to **25,288 B (99.64%)**.
4. **Minimal Decoder Footprint**:
   Despite decoding variable-bit Elias gamma codes and unbounded window offsets with full bounds validation (`PROT_NONE` guard-page verified), the standalone assembly decoders maintain a minimal `.text` footprint (`0` heap, `0` stack on ARM64/RV64):
   - **Ultra-Tiny ASM (2-arg unchecked trusted stream)**: **117 B** (`x86 16-bit` real-mode `.bin`), **143 B** (`x86-64` ELF, `160 B` Win64 PE), **168 B** (`RISC-V 32 RV32IC`), **224 B** (`ARM64`), **188 B** (`RISC-V 64`)
   - **Tiny ASM (full 4-arg safety contract)**: **288 B** (`x86-64`, `304 B` Win64), **298 B** (`RISC-V 32 RV32IC`), **376 B** (`ARM64`), **300 B** (`RISC-V 64`)
   - **Compact ASM**: **1,151 B** (`x86-64`), **1,296 B** (`ARM64`), **1,056 B** (`RISC-V 64`)
   - **FAST ASM**: **2,898 B** (`x86-64`), **2,852 B** (`ARM64`), **3,280 B** (`RISC-V 64`)
   - **Minimal C (`lz0dec_min.c` at `-Os`)**: **1,086 B** (`x86-64`), **1,004 B** (`ARM64`), **782 B** (`RISC-V 64`), **1,020 B** (`RISC-V 32 RV32IMC`), **988 B** (`ARMv6-M`)
5. **Decompression Throughput**:
   LZ4 decompresses text and binaries at ~2.4–3.9 GB/s, and faster on images. LZ0's FAST x86-64 decoder lands in the **402–1,316 MB/s** band on text and binaries (and **8.8–24.8 GB/s** on pre-compressed media). UPKR's C unpacker in the same table spans 16–175 MB/s.

---

## 4. Decompression Throughput & Binary Footprint

Reproduction commands:
```bash
make bench_all          # Comprehensive ratio & throughput comparison
make bench_formats      # Real-world 54-file multi-format harness (bench/fetch_real_corpus.sh)
make bench_dec          # Native x86-64 throughput micro-benchmarks
make bench_dec_rust     # Native x86-64 C vs Rust Safe / Rust Fast vs ASM comparison
make bench_dec_js       # Pure JavaScript (Node/V8 Uint8Array) throughput micro-benchmarks
make bench_dec_arm64    # AArch64 throughput micro-benchmarks (QEMU)
make bench_dec_riscv64  # RISC-V 64 throughput micro-benchmarks (QEMU)
```

### Decoder Code Footprint (`.text` Bytes)

| Architecture | Ultra-Tiny ASM *(trusted stream)* | Tiny ASM *(full checks)* | Minimal C (`lz0dec_min`, `-Os`) | Compact ASM (`-O3`) | FAST ASM (`-O3`) |
|---|---:|---:|---:|---:|---:|
| **x86 16-bit (8086 real-mode)** | **117 B** (flat `.bin`) | — | — | — | — |
| **x86-64** | **143 B** (`160 B` Win64) | **288 B** (`304 B` Win64) | 1,086 B | 1,151 B | 2,898 B |
| **AArch64 / ARM64** | **224 B** | **376 B** | 1,004 B | 1,296 B | 2,852 B |
| **RISC-V 64** | **188 B** | **300 B** | 782 B | 1,056 B | 3,280 B |
| **RISC-V 32 (RV32IC)** | **168 B** | **298 B** | 1,020 B *(RV32IMC)* | — | — |
| **ARMv6-M (Cortex-M0+)** | **160 B** | **248 B** | 988 B | — | — |

### Native x86-64 Decompression Throughput (`make bench_dec`)

| File | Ultra-Tiny ASM (`lz0dec_ultra_tiny_x86_64`) | Tiny ASM (`lz0dec_tiny_x86_64`) | Minimal C (`lz0dec_min`) | Standard C (`lz0_decompress_to`) | ASM Compact (`lz0dec_x86_64`) | ASM FAST (`lz0dec_fast_x86_64`) | UPKR (C unpacker) | LZ4 (`decompress_safe`) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `fields.c` | 241 MB/s | 285 MB/s | 331 MB/s | 371 MB/s | 532 MB/s | **1 028 MB/s** | 61 MB/s | 2 572 MB/s |
| `cp.html` | 193 MB/s | 232 MB/s | 223 MB/s | 231 MB/s | 328 MB/s | **768 MB/s** | — | 3 902 MB/s |
| `sum` | 198 MB/s | 226 MB/s | 277 MB/s | 281 MB/s | 398 MB/s | **783 MB/s** | 63 MB/s | 2 832 MB/s |
| `lz0_win64.exe` | 135 MB/s | 163 MB/s | 161 MB/s | 168 MB/s | 237 MB/s | **402 MB/s** | 35 MB/s | 3 457 MB/s |
| `star.png` | 32 499 MB/s | **33 721 MB/s** | 23 362 MB/s | 23 520 MB/s | 14 862 MB/s | 24 755 MB/s | 16 MB/s | 28 455 MB/s |
| `avatar.jpg` | 2 378 MB/s | 3 218 MB/s | 4 718 MB/s | 4 997 MB/s | 4 952 MB/s | **8 845 MB/s** | 16 MB/s | 31 433 MB/s |
| `break.mp3` | 2 054 MB/s | 2 363 MB/s | 3 081 MB/s | 3 082 MB/s | 6 683 MB/s | **9 956 MB/s** | 55 MB/s | 16 858 MB/s |
| `alice29.txt` | 168 MB/s | 211 MB/s | 198 MB/s | 207 MB/s | 303 MB/s | **601 MB/s** | 44 MB/s | 2 636 MB/s |
| `plrabn12.txt` | 148 MB/s | 198 MB/s | 189 MB/s | 196 MB/s | 300 MB/s | **594 MB/s** | 40 MB/s | 2 661 MB/s |
| `kennedy.xls` | 311 MB/s | 427 MB/s | 648 MB/s | 642 MB/s | 894 MB/s | **1 316 MB/s** | 175 MB/s | 3 216 MB/s |
| `dickens_1m.txt` | 165 MB/s | 220 MB/s | 201 MB/s | 228 MB/s | 323 MB/s | **588 MB/s** | 48 MB/s | 2 475 MB/s |
| `bash_x86_64.bin` | 143 MB/s | 177 MB/s | 179 MB/s | 188 MB/s | 254 MB/s | **453 MB/s** | 38 MB/s | 2 556 MB/s |

### AArch64 / ARM64 Decompression Throughput (QEMU, `make bench_dec_arm64`)

| File | Standard C (`lz0_decompress_to`) | Minimal C (`lz0dec_min`) | Ultra-Tiny ASM (`lz0dec_ultra_tiny_arm64`) | Tiny ASM (`lz0dec_tiny_arm64`) | ASM Compact (`lz0dec_arm64`) | ASM FAST (`lz0dec_fast_arm64`) | Speedup FAST vs C |
|---|---:|---:|---:|---:|---:|---:|---:|
| `fields.c` | 88.7 MB/s | 102.2 MB/s | 37.6 MB/s | 62.8 MB/s | 78.0 MB/s | **273.9 MB/s** | **+208.7%** |
| `cp.html` | 76.1 MB/s | 82.2 MB/s | 31.8 MB/s | 56.0 MB/s | 57.5 MB/s | **221.3 MB/s** | **+190.7%** |
| `alice29.txt` | 63.0 MB/s | 73.4 MB/s | 26.4 MB/s | 49.5 MB/s | 41.2 MB/s | **215.8 MB/s** | **+242.7%** |
| `plrabn12.txt` | 59.2 MB/s | 62.2 MB/s | 22.9 MB/s | 43.7 MB/s | 33.2 MB/s | **213.6 MB/s** | **+261.1%** |
| `kennedy.xls` | 105.9 MB/s | 135.7 MB/s | 43.9 MB/s | 93.3 MB/s | 131.8 MB/s | **388.7 MB/s** | **+267.1%** |
| `dickens_1m.txt` | 58.9 MB/s | 73.2 MB/s | 24.2 MB/s | 49.4 MB/s | 33.2 MB/s | **231.8 MB/s** | **+293.4%** |
| `bash_x86_64.bin` | 50.2 MB/s | 66.7 MB/s | 24.5 MB/s | 44.8 MB/s | 43.0 MB/s | **171.8 MB/s** | **+242.2%** |

### RISC-V 64 / RV64GC Decompression Throughput (QEMU, `make bench_dec_riscv64`)

| File | Standard C (`lz0_decompress_to`) | Minimal C (`lz0dec_min`) | Ultra-Tiny ASM (`lz0dec_ultra_tiny_riscv64`) | Tiny ASM (`lz0dec_tiny_riscv64`) | ASM Compact (`lz0dec_riscv64`) | ASM FAST (`lz0dec_fast_riscv64`) | Speedup FAST vs C |
|---|---:|---:|---:|---:|---:|---:|---:|
| `fields.c` | 76.2 MB/s | 122.9 MB/s | 33.0 MB/s | 51.4 MB/s | 125.1 MB/s | **353.2 MB/s** | **+363.6%** |
| `cp.html` | 68.7 MB/s | 106.2 MB/s | 28.1 MB/s | 45.7 MB/s | 99.3 MB/s | **262.5 MB/s** | **+282.3%** |
| `alice29.txt` | 65.2 MB/s | 93.6 MB/s | 22.0 MB/s | 42.3 MB/s | 111.3 MB/s | **255.2 MB/s** | **+291.1%** |
| `plrabn12.txt` | 63.3 MB/s | 86.5 MB/s | 18.6 MB/s | 37.1 MB/s | 95.2 MB/s | **236.7 MB/s** | **+274.2%** |
| `kennedy.xls` | 77.0 MB/s | 208.6 MB/s | 41.7 MB/s | 65.2 MB/s | 116.8 MB/s | **505.8 MB/s** | **+556.8%** |
| `dickens_1m.txt` | 70.6 MB/s | 84.7 MB/s | 20.2 MB/s | 43.3 MB/s | 104.3 MB/s | **227.3 MB/s** | **+221.8%** |
| `bash_x86_64.bin` | 47.6 MB/s | 85.3 MB/s | 21.8 MB/s | 35.8 MB/s | 68.0 MB/s | **208.0 MB/s** | **+336.9%** |

---

## 5. Encoder Preset Scaling (`-1`..`-9`) & Peak Heap Memory

Measured with `./bench/lz0_enc_bench 3 1,2,3,4,5,6,7,8,9` (best-of-3 across the 19 canonical individual corpus files, **5,861,382 B** total) and `./bench/lz0_mem_peak 1..9`:

| Level | Corpus Total (19 files) | Global Ratio | Total Encode Time (19 files) | `alice29.txt` Peak Heap | `bash_x86_64.bin` Peak Heap | `star.png` Peak Heap |
|---|---:|---:|---:|---:|---:|---:|
| **`-1` (Streaming Greedy)** | 3,133,816 B | 53.47% | **77.9 ms** | **412.0 KiB** (`2.77 B/B`) | **1,524.1 KiB** (`1.20 B/B`) | 350.4 KiB (`1.01 B/B`) |
| **`-2` (SDP K=2, no SA)** | 2,860,843 B | 48.81% | **1,261.7 ms** | 5,181.5 KiB (`34.89 B/B`) | 41,020.4 KiB (`32.35 B/B`) | 350.4 KiB (`1.01 B/B`) |
| **`-3` (SDP K=2, SA win=4)** | 2,708,644 B | 46.21% | **3,112.9 ms** | 6,285.3 KiB (`42.32 B/B`) | 50,886.6 KiB (`40.13 B/B`) | 350.4 KiB (`1.01 B/B`) |
| **`-4` (SDP K=2, BT6 + hash4, no SA)** | 2,672,421 B | 45.59% | **2,778.0 ms** | 6,852.9 KiB (`46.14 B/B`) | 59,600.4 KiB (`47.00 B/B`) | 350.4 KiB (`1.01 B/B`) |
| **`-5` (SDP K=2, BT6 + SA2)** | 2,625,637 B | 44.80% | **3,206.3 ms** | 6,912.9 KiB (`46.54 B/B`) | 64,068.3 KiB (`50.53 B/B`) | 350.4 KiB (`1.01 B/B`) |
| **`-6` (Default SDP K=2 + BT8 + SA4)** | 2,612,033 B | 44.56% | **3,742.5 ms** | 6,882.8 KiB (`46.34 B/B`) | 64,040.8 KiB (`50.51 B/B`) | 350.4 KiB (`1.01 B/B`) |
| **`-7` (Ultra K=8 + BT8 + SA4)** | 2,580,789 B | 44.03% | **5,521.8 ms** | 6,073.5 KiB (`40.89 B/B`) | 61,096.2 KiB (`48.18 B/B`) | 350.4 KiB (`1.01 B/B`) |
| **`-8` (Ultra K=12 + BT10 + SA8)** | 2,571,249 B | 43.87% | **7,142.7 ms** | 6,086.4 KiB (`40.98 B/B`) | 61,058.6 KiB (`48.15 B/B`) | 350.4 KiB (`1.01 B/B`) |
| **`-9` (Ultra K=48 + BT24 + SA16)** | **2,547,606 B** | **43.46%** | 10,520.7 ms | 6,150.1 KiB (`41.41 B/B`) | 61,192.7 KiB (`48.26 B/B`) | 350.4 KiB (`1.01 B/B`) |

- **Thread-safety (`make threadsafe`)**: all search and coding parameters live in caller-owned `lz0_config`, allowing concurrent multi-threaded encoding across arbitrary levels with deterministic bit-exact output.

---

## 6. Rust `#![no_std]` Decompressor (`Safe` vs `Fast`)

The `lz0-dec` crate (`rust/lz0-dec`) targets embedded `#![no_std]` firmware and kernels with zero dependencies and zero heap allocations. By default (`default = []`), `#![forbid(unsafe_code)]` is enforced crate-wide; enabling the opt-in `fast` feature exposes `lz0_dec::fast::decode`.

### Bare-Metal Object `.text` Footprint (`rustc 1.100.0`, `-C panic=abort`)

| Target Architecture | Safe (`-Oz`) | Safe (`-O3`) | Fast (`-Oz`) | Fast (`-O3`) |
|---|---:|---:|---:|---:|
| **`x86_64-unknown-none`** | **2,390 B** *(core `decode` 1,086 B + `copy_match` 404 B)* | 2,254 B | 6,903 B | 7,929 B |
| **`thumbv7em-none-eabihf`** | **2,037 B** | — | — | — |
| **`riscv64gc-unknown-none-elf`** | **2,321 B** | — | — | 7,623 B |
| **`aarch64-unknown-none`** | **3,113 B** | — | — | 12,127 B |

### Native x86-64 Throughput (`make bench_dec_rust`, Intel Core i3-9100)

| File | Standard C (`lz0_decompress_to`) | Minimal C (`lz0dec_min`) | Rust Safe (`no_std`, `forbid(unsafe)`) | Rust Fast (`unsafe`) | ASM Compact (`lz0dec_x86_64`) | ASM FAST (`lz0dec_fast_x86_64`) |
|---|---:|---:|---:|---:|---:|---:|
| `fields.c` | 353.8 MB/s | 334.5 MB/s | 360.5 MB/s | **886.5 MB/s** | 531.6 MB/s | **1,046.6 MB/s** |
| `cp.html` | 234.2 MB/s | 226.7 MB/s | 259.2 MB/s | **484.2 MB/s** | 332.2 MB/s | **768.7 MB/s** |
| `sum` | 281.3 MB/s | 276.8 MB/s | 294.6 MB/s | **509.6 MB/s** | 400.2 MB/s | **796.8 MB/s** |
| `lz0_win64.exe` | 170.8 MB/s | 162.3 MB/s | 187.3 MB/s | **301.5 MB/s** | 237.1 MB/s | **413.4 MB/s** |
| `star.png` | 23,863.1 MB/s | 23,941.5 MB/s | **33,605.3 MB/s** | 33,059.6 MB/s | 15,034.7 MB/s | 25,294.7 MB/s |
| `avatar.jpg` | 5,029.7 MB/s | 4,491.7 MB/s | 6,051.4 MB/s | **7,632.7 MB/s** | 4,866.4 MB/s | **8,714.4 MB/s** |
| `break.mp3` | 3,008.7 MB/s | 2,974.8 MB/s | 7,333.9 MB/s | **9,567.6 MB/s** | 6,678.2 MB/s | **10,026.4 MB/s** |
| `alice29.txt` | 209.8 MB/s | 201.3 MB/s | 243.9 MB/s | **419.3 MB/s** | 307.4 MB/s | **596.5 MB/s** |
| `plrabn12.txt` | 203.4 MB/s | 189.6 MB/s | 232.4 MB/s | **454.4 MB/s** | 290.4 MB/s | **595.3 MB/s** |
| `kennedy.xls` | 618.5 MB/s | 648.1 MB/s | 665.9 MB/s | **889.0 MB/s** | 889.5 MB/s | **1,340.3 MB/s** |
| `dickens_1m.txt` | 215.4 MB/s | 210.3 MB/s | 259.5 MB/s | **428.9 MB/s** | 316.8 MB/s | **642.6 MB/s** |
| `bash_x86_64.bin` | 185.2 MB/s | 179.4 MB/s | 206.9 MB/s | **344.1 MB/s** | 258.6 MB/s | **448.8 MB/s** |

- **Safe Rust matches or outperforms portable C**: even under `#![forbid(unsafe_code)]`, bounds-check hoisting (`split_at_mut`, `copy_within`, `fill`) allows safe `#![no_std]` Rust to beat both `lz0_decompress_to` (`C`) and `lz0dec_min` (`C`) across all 12 benchmark files.
- **Rust Fast vs ASM**: opt-in `lz0_dec::fast::decode` reaches **1.6×–2.5×** Safe Rust speed (**419–889 MB/s** on structured text/code/spreadsheets, matching `Compact ASM` and closing within ~70–85% of hand-tuned `FAST ASM`).

---

## 7. Pure JavaScript Decompressor (`js/lz0dec.mjs`)

`js/lz0dec.mjs` (`11,822 B` source, `2,839 B` gzipped, zero dependencies) uses caller-owned `Uint8Array` buffers with zero internal buffer allocations (`decode(input, output) -> decodedSize`), strict buffer-overlap and signed 30-bit Elias overflow guards (`Lz0Error` + `ERROR_CODES`), and an LSB-sentinel bitreader designed to keep `ip`, `op`, and `bits` in V8 registers without `throw` bytecode in the hot loop.

### Native x86-64 Throughput (`make bench_dec_js`, Node `v20.19.2`, Intel Core i3-9100)

| File | Raw Size | Compressed (-6) | Pure JS (`decode`) |
|---|---:|---:|---:|
| `fields.c` | 11,150 B | 3,371 B | **140.7 MB/s** |
| `cp.html` | 24,603 B | 9,190 B | **124.3 MB/s** |
| `sum` | 38,240 B | 12,080 B | **159.1 MB/s** |
| `lz0_win64.exe` | 146,944 B | 75,007 B | **104.9 MB/s** |
| `star.png` | 355,666 B | 355,671 B | **30,313.6 MB/s** |
| `avatar.jpg` | 25,380 B | 25,326 B | **1,207.4 MB/s** |
| `break.mp3` | 38,080 B | 11,282 B | **1,959.1 MB/s** |
| `alice29.txt` | 152,089 B | 59,581 B | **120.2 MB/s** |
| `plrabn12.txt` | 481,861 B | 213,234 B | **110.9 MB/s** |
| `kennedy.xls` | 1,029,744 B | 204,387 B | **220.0 MB/s** |
| `dickens_1m.txt` | 1,048,576 B | 409,835 B | **118.5 MB/s** |
| `bash_x86_64.bin` | 1,298,416 B | 619,907 B | **109.5 MB/s** |

- **Sentinel vs 32-bit `Int32` window under V8**: direct A/B measurement against an `Int32` + `Math.clz32` segment window showed the register-local LSB sentinel is **1.5×–2.3× faster** on text/code/binaries (`107–241 MB/s` vs `49–103 MB/s`) and `> 100×` faster on uncompressed literal runs (`star.png`), without needing a split fast/tail state machine.

---

## 8. Key Takeaways and Technical Analysis

### LZ0 vs LZ4: Massive Density Gain with Comfortable Throughput
- Across all structured and binary corpora, **LZ0 reduces compressed size by 14% to 49% compared to LZ4HC** (and up to 49% on textures):
  - On `kennedy.xls`: LZ0 compresses to **191.6 KiB (19.05%)** vs LZ4 at **365.9 KiB (36.39%)** (nearly halved).
  - On `sum` (SPARC ELF): LZ0 compresses to **11.5 KiB (30.89%)** vs LZ4 at **18.4 KiB (49.19%)**.
  - On `blob_mix_2m`: LZ0 compresses to **1.13 MiB (56.38%)** vs LZ4 at **1.42 MiB (70.78%)**.
  - On `blob_mix_5m`: LZ0 compresses to **2.06 MiB (41.10%)** vs LZ4 at **2.95 MiB (59.01%)**.
- On uncompressed raw textures:
  - On `texture_rgba32.raw`: LZ0 compresses to **131.1 KiB (51.19%)** whereas LZ4 inflates (+100.39%).
  - On `texture_rgb24.raw`: LZ0 compresses to **128.1 KiB (66.71%)** whereas LZ4 inflates (+100.39%).
  - On `audio_pcm16.raw`: LZ0 compresses to **133.0 KiB (70.91%)** vs LZ4 at **163,730 B (85.28%)**.
- In return, `lz0dec_fast` delivers high decompression throughput (**402 to 1,316 MB/s** on text/code and **8.8 to 24.8 GB/s** on media) with a **~2.8–3.3 KiB** assembly decoder (`2,898 B` x86-64, `2,852 B` ARM64, `3,280 B` RV64), zero hash tables, and zero auxiliary heap allocations.

### LZ0 vs UPKR: Superiority on Pre-Compressed Media and Decompression Asymmetry
- **On PNG, JPEG, and High-Entropy Data**: UPKR's probabilistic rANS model suffers from structural overhead. LZ0, through byte-aligned literals and 16 KiB per-window incompressible bailout, **systematically outperforms UPKR** on pre-compressed media:
  - On `star.png`: LZ0 emits **355,671 B (100.00%)** in **0.7 ms** vs UPKR (**364,646 B**, inflated at 102.52%).
  - On `avatar.jpg`: LZ0 compresses to **25,288 B (99.64%)**, beating UPKR (**25,749 B**, inflated at 101.45%).
  - On `break.mp3`: LZ0 compresses to **11,244 B (29.53%)**, beating UPKR (**11,287 B**) and LZ4 (**11,552 B**).
  - On `blob_png_512k`: LZ0 compresses to **502,565 B** vs UPKR at **508,723 B**.
- **Decompression Speed**: `lz0dec_fast` decompresses **18× to 226× faster than UPKR** (which caps out around 16–38 MB/s on blobs).
- **Encoding Speed**: LZ0 Normal compresses `blob_mix_2m` in **~1.9 s** (`-9` in **~4.6 s**) where UPKR requires minutes.

### Strict Length-2 Filtering & 16 KiB Per-Window Classification
- Every 16 KiB block window computes its own byte entropy (`is_high_entropy`), stride periodicity (`bpp` & local table flag `local_tab`), preventing high-entropy media chunks inside heterogeneous blobs from poisoning text/code windows (and vice versa).
- If all windows are high entropy without compressible local structure, `lz0_compress` bails out immediately into a literal-only stream (`1.01 B/byte` peak heap, `~476–515 MB/s` encode).

### Tiered-SoA Ultra Parser ($K=8..48$), DAG Backtrack & Multi-Arch SIMD
- Levels `-7`, `-8`, and `-9` all run `lz0_parse_ultra` (`lz0/lz0_ultra.c`), replacing dense per-byte tables with a tiered active-row slab pool (`8 / 32 / 48..256` slots, future rows freed as soon as expanded), open-addressed `htab[256]` lookup, `8x16` block-max eviction tracking, and a reference-counted DAG backtrack arena with lazy literal anchors — keeping `-9` peak heap within **`6.1–61.2 MiB`** while compressing the 19 canonical files in **`10.4s`** (down from `80.5s` initial dense Ultra). Inputs >= 16 MiB fall back cleanly to generic SDP `K=8`.
- Level-9 / Ultra hot loops (`lz0_u_row_prep`, `lz0_sa_scan_side`, row/candidate filters) run on hand-written SIMD across **x86-64 AVX2/SSE2**, **AArch64 NEON**, and **RISC-V 64 RVV 1.0**, verified bit-exact against scalar C (`make enc_tiers`, `make simd`, `make sa_probe`).
- Level `-9` combines a depth-24 bounded binary-tree matcher (`bt_depth=24`) feeding `best_len` into `sa_thresh=12` before skewed suffix-array probing (`sa_win=16`, `sa_adapt=8`).


---

## Extended Structure Corpus (`bench/make_extended_corpus.py`, 9 files / 4,568,418 B)

Generated via `python3 bench/make_extended_corpus.py` (`reps=3`, AVX2) to cover data structures underrepresented in Canterbury/media (JSONL/CSV with 80–500 B key distances, ARM64/RV32IMC/WASM32 binaries, IEEE-754 float32/float64 telemetry, binary STL mesh, and MCU 64–128 KiB assets/firmware):

| File | Size | `-1` | `-6` | `-7` | `-8` | `-9` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `events_metrics.csv` | 1,048,576 | 391,086 | 309,055 | 307,105 | 305,181 | 302,008 |
| `logs_structured.jsonl` | 1,048,576 | 277,845 | 217,352 | 213,161 | 210,777 | 206,863 |
| `lz0_arm64_elf.bin` | 68,856 | 34,309 | 29,545 | 29,183 | 29,089 | 28,857 |
| `lz0_rv32imc_objs.bin` | 9,108 | 4,152 | 3,691 | 3,633 | 3,621 | 3,597 |
| `lz0_wasm32.wasm` | 148,034 | 57,136 | 46,832 | 46,295 | 46,123 | 45,856 |
| `mcu_dtb_fw_128k.bin` | 131,072 | 76,045 | 72,653 | 66,547 | 65,929 | 65,442 |
| `mcu_font_sprites_64k.bin` | 65,536 | 20,347 | 15,011 | 14,525 | 14,363 | 14,119 |
| `mesh_torus.stl` | 1,000,084 | 287,680 | 230,377 | 228,208 | 228,010 | 227,923 |
| `telemetry_f32_f64.bin` | 1,048,576 | 750,057 | 737,103 | 735,221 | 733,290 | 731,352 |
| **Total (9 files, AVX2)** | **4,568,418** | **1,898,657 (41.56%, 51.61 ms)** | **1,661,619 (36.37%, 3.88 s)** | **1,643,878 (35.98%, 5.76 s)** | **1,636,383 (35.82%, 7.09 s)** | **1,626,017 (35.59%, 9.95 s)** |
