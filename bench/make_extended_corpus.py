#!/usr/bin/env python3
"""Generate deterministic extended structure corpus in bench/ext_corpus/.

Covers real-world data structures beyond Canterbury/media:
  1. JSONL / CSV structured logs with variable 80-500 B key distances
  2. Non-x86 binaries: WASM32 (LEB128), ARM64 ELF, RV32IMC ELF
  3. IEEE-754 float32/float64 telemetry + binary STL 3D mesh
  4. MCU 4-256 KiB assets (tiles/sprites/palette + DTB/firmware blob)
"""

import math
import os
import random
import shutil
import struct
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "bench", "ext_corpus")
os.makedirs(OUT_DIR, exist_ok=True)


def gen_jsonl(path: str, target_bytes: int = 1024 * 1024) -> None:
    rng = random.Random(0x4C5A304A)
    services = ["auth-edge", "ingest-worker", "billing-api", "cache-proxy", "search-idx"]
    regions = ["eu-west-1", "eu-central-1", "us-east-1", "ap-northeast-1"]
    routes = ["/v1/compress", "/v1/decompress", "/v2/tokens/verify", "/healthz", "/metrics"]
    levels = ["INFO", "INFO", "INFO", "WARN", "DEBUG", "ERROR"]
    parts = []
    total = 0
    seq = 100000
    while total < target_bytes:
        seq += 1
        svc = services[seq % len(services)]
        reg = regions[(seq >> 2) % len(regions)]
        lvl = levels[rng.randrange(len(levels))]
        route = routes[rng.randrange(len(routes))]
        ms = round(0.4 + rng.random() * 48.0, 3)
        b_in = rng.randint(256, 65536)
        b_out = int(b_in * (0.35 + 0.35 * rng.random()))
        ts = f"2026-12-03T{(seq // 3600) % 24:02d}:{(seq // 60) % 60:02d}:{seq % 60:02d}.{rng.randrange(1000):03d}Z"
        extra = ""
        if rng.random() < 0.35:
            tags = ",".join(f'"t{rng.randrange(12)}"' for _ in range(rng.randint(1, 5)))
            extra = f',"tags":[{tags}],"retry":{rng.randrange(3)}'
        if lvl == "ERROR":
            extra += f',"err":{{"code":{rng.choice([400,404,429,500,503])},"trace":"tr-{rng.getrandbits(48):012x}"}}'
        line = (
            f'{{"ts":"{ts}","lvl":"{lvl}","svc":"{svc}","region":"{reg}",'
            f'"req_id":"{seq:08x}-{rng.getrandbits(32):08x}","route":"{route}",'
            f'"bytes_in":{b_in},"bytes_out":{b_out},"dur_ms":{ms}{extra}}}\n'
        ).encode("utf-8")
        parts.append(line)
        total += len(line)
    with open(path, "wb") as f:
        f.write(b"".join(parts)[:target_bytes])


def gen_csv(path: str, target_bytes: int = 1024 * 1024) -> None:
    rng = random.Random(0x4C5A3043)
    cats = ["SENSOR_A", "SENSOR_B", "VALVE_CTRL", "MOTOR_PWM", "BAT_BMS"]
    states = ["OK", "OK", "OK", "WARN_TEMP", "CALIB", "SLEEP"]
    parts = [b"timestamp_ms,node_id,subsystem,state,v_bus_mv,i_ma,temp_c,crc_ok\n"]
    total = len(parts[0])
    t = 1700000000000
    row = 0
    while total < target_bytes:
        row += 1
        t += rng.randint(10, 250)
        node = f"n-{(row % 64):03d}"
        sub = cats[rng.randrange(len(cats))]
        st = states[rng.randrange(len(states))]
        v = 3300 + rng.randint(-45, 45)
        i = round(120.0 + 40.0 * math.sin(row * 0.05) + rng.gauss(0, 2.5), 2)
        tc = round(36.5 + 4.0 * math.cos(row * 0.01) + rng.gauss(0, 0.15), 2)
        crc = 1 if rng.random() > 0.01 else 0
        line = f"{t},{node},{sub},{st},{v},{i},{tc},{crc}\n".encode("ascii")
        parts.append(line)
        total += len(line)
    with open(path, "wb") as f:
        f.write(b"".join(parts)[:target_bytes])


def gen_telemetry_floats(path: str, target_bytes: int = 1024 * 1024) -> None:
    """Interleaved 48-byte packets with float32 & float64 IMU/sensor signals."""
    rng = random.Random(0x4C5A3046)
    pkt_fmt = "<QddfffffI"  # 8 + 16 + 20 + 4 = 48 B -> +16 B = 64 B
    buf = bytearray()
    n = target_bytes // 64
    for idx in range(n):
        ts_us = 1000000000 + idx * 1000
        lat = 48.8566 + 0.0001 * math.sin(idx * 0.002) + rng.gauss(0, 1e-6)
        lon = 2.3522 + 0.0001 * math.cos(idx * 0.002) + rng.gauss(0, 1e-6)
        ax = 0.02 * math.sin(idx * 0.03) + rng.gauss(0, 0.004)
        ay = -0.01 * math.cos(idx * 0.03) + rng.gauss(0, 0.004)
        az = 9.80665 + rng.gauss(0, 0.008)
        gx = rng.gauss(0, 0.015)
        gy = rng.gauss(0, 0.015)
        gz = 0.05 + rng.gauss(0, 0.01)
        flags = (idx & 0xFF) | ((idx // 100) << 16)
        buf.extend(struct.pack(pkt_fmt, ts_us, lat, lon, ax, ay, az, gx, gy, flags))
        buf.extend(struct.pack("<fIII", gz, idx, idx ^ 0xA5A55A5A, idx * 3 + 1))
    with open(path, "wb") as f:
        f.write(buf)


def gen_binary_stl(path: str, n_tris: int = 20000) -> None:
    """Binary STL torus surface (1,000,084 bytes for 20,000 triangles)."""
    hdr = b"LZ0 binary STL torus benchmark".ljust(80, b"\0")
    out = bytearray(hdr)
    out.extend(struct.pack("<I", n_tris))
    u_steps = 100
    v_steps = max(1, n_tris // (2 * u_steps))
    R, r = 10.0, 3.0

    def pt(ui: int, vi: int):
        u = 2.0 * math.pi * (ui % u_steps) / u_steps
        v = 2.0 * math.pi * (vi % v_steps) / v_steps
        c = R + r * math.cos(v)
        return (c * math.cos(u), c * math.sin(u), r * math.sin(v))

    def tri(p1, p2, p3):
        ux, uy, uz = p2[0] - p1[0], p2[1] - p1[1], p2[2] - p1[2]
        vx, vy, vz = p3[0] - p1[0], p3[1] - p1[1], p3[2] - p1[2]
        nx = uy * vz - uz * vy
        ny = uz * vx - ux * vz
        nz = ux * vy - uy * vx
        ln = math.sqrt(nx * nx + ny * ny + nz * nz) or 1.0
        return struct.pack(
            "<12fH",
            nx / ln, ny / ln, nz / ln,
            p1[0], p1[1], p1[2],
            p2[0], p2[1], p2[2],
            p3[0], p3[1], p3[2],
            0,
        )

    count = 0
    for ui in range(u_steps):
        for vi in range(v_steps):
            if count >= n_tris:
                break
            p00 = pt(ui, vi)
            p10 = pt(ui + 1, vi)
            p11 = pt(ui + 1, vi + 1)
            p01 = pt(ui, vi + 1)
            out.extend(tri(p00, p10, p11))
            count += 1
            if count < n_tris:
                out.extend(tri(p00, p11, p01))
                count += 1
    with open(path, "wb") as f:
        f.write(out)


def gen_mcu_assets(font_path: str, fw_path: str) -> None:
    rng = random.Random(0x4C5A304D)
    # 1. 64 KiB MCU UI sprites + RGB565 LUT + 8x16 glyph bitmaps
    buf = bytearray()
    for i in range(256):
        r5 = (i * 31) // 255
        g6 = ((i * 7) & 63)
        b5 = 31 - ((i * 3) & 31)
        buf.extend(struct.pack("<H", (r5 << 11) | (g6 << 5) | b5))
    # 256 bitmap glyphs (16 bytes each = 4 KiB)
    for g in range(256):
        for row in range(16):
            if row in (0, 15) or g < 32:
                buf.append(0x00)
            else:
                v = ((g * 17 + row * 9) & 0x7E) | 0x18
                buf.append(v)
    # Tiled 8bpp indexed sprites up to 64 KiB
    while len(buf) < 64 * 1024:
        tile = len(buf) // 64
        for y in range(8):
            for x in range(8):
                px = ((x ^ y) + (tile & 15)) & 31
                if x in (0, 7) or y in (0, 7):
                    px = 1
                if rng.random() < 0.08:
                    px ^= rng.randint(1, 3)
                buf.append(px)
    with open(font_path, "wb") as f:
        f.write(buf[: 64 * 1024])

    # 2. 128 KiB MCU firmware/DTB-like blob (vector table + FDT strings + opcodes + const LUTs)
    fw = bytearray()
    # Vector table (64 x uint32)
    for idx in range(64):
        fw.extend(struct.pack("<I", 0x08001000 + (idx & 15) * 64 + (idx // 16) * 4))
    # FDT-like string table + node records
    props = [b"compatible\0", b"reg\0", b"interrupts\0", b"clock-frequency\0", b"status\0", b"okay\0"]
    for i in range(256):
        fw.extend(struct.pack(">III", 0x00000003, len(props[i % len(props)]), (i * 11) & 0xFF))
        fw.extend(props[i % len(props)])
        fw.extend(b"\0" * ((-len(fw)) & 3))
    # CRC32/sin LUT + structured opcode patterns up to 128 KiB
    for i in range(256):
        c = i
        for _ in range(8):
            c = (0xEDB88320 ^ (c >> 1)) if (c & 1) else (c >> 1)
        fw.extend(struct.pack("<I", c))
    while len(fw) < 128 * 1024:
        pc = len(fw)
        op16 = 0x4501 ^ ((pc & 0x3F) << 2) ^ (rng.randrange(16) << 7)
        if (pc & 6) == 0:
            fw.extend(struct.pack("<H", op16))
        else:
            op32 = 0x00000013 | ((rng.randrange(32) & 0x1F) << 7) | ((pc & 0xFFF) << 20)
            fw.extend(struct.pack("<I", op32))
    with open(fw_path, "wb") as f:
        f.write(fw[: 128 * 1024])


def gen_cross_binaries() -> None:
    wasm_src = os.path.join(ROOT, "wasm", "lz0.wasm")
    if os.path.exists(wasm_src):
        shutil.copy2(wasm_src, os.path.join(OUT_DIR, "lz0_wasm32.wasm"))

    srcs = [
        os.path.join(ROOT, "lz0", f)
        for f in ("lz0_cost.c", "lz0_parse.c", "lz0_emit.c", "lz0_compress.c", "lz0dec_ref.c", "lz0dec_min.c")
    ]
    arm64_cc = shutil.which("aarch64-linux-gnu-gcc")
    if arm64_cc:
        out_arm = os.path.join(OUT_DIR, "lz0_arm64_elf.bin")
        objs = []
        for idx, s in enumerate(srcs):
            obj = os.path.join(OUT_DIR, f"_tmp_arm_{idx}.o")
            subprocess.run([arm64_cc, "-O2", "-c", "-Ilz0", s, "-o", obj], cwd=ROOT, check=True)
            objs.append(obj)
        with open(out_arm, "wb") as dst:
            for o in objs:
                with open(o, "rb") as src:
                    dst.write(src.read())
                os.remove(o)

    clang = shutil.which("clang")
    if clang:
        out_rv32 = os.path.join(OUT_DIR, "lz0_rv32imc.o")
        cmd = [
            clang, "--target=riscv32", "-march=rv32imc", "-mabi=ilp32",
            "-Os", "-c", "-Ilz0",
            os.path.join(ROOT, "lz0", "lz0dec_min.c"),
            "-o", out_rv32,
        ]
        # Append compressed asm + ref object concatenated for realistic RV32IMC code+data size
        out_rv32_ref = os.path.join(OUT_DIR, "_tmp_rv32_ref.o")
        out_rv32_asm = os.path.join(OUT_DIR, "_tmp_rv32_asm.o")
        subprocess.run(cmd, cwd=ROOT, check=True)
        subprocess.run(
            [clang, "--target=riscv32", "-march=rv32imc", "-mabi=ilp32", "-Os", "-c", "-Ilz0",
             os.path.join(ROOT, "lz0", "lz0dec_ref.c"), "-o", out_rv32_ref],
            cwd=ROOT, check=True,
        )
        subprocess.run(
            [clang, "--target=riscv32", "-march=rv32imc", "-mabi=ilp32", "-c",
             os.path.join(ROOT, "lz0", "lz0dec_tiny_riscv32.S"), "-o", out_rv32_asm],
            cwd=ROOT, check=True,
        )
        rv32_bin = os.path.join(OUT_DIR, "lz0_rv32imc_objs.bin")
        with open(rv32_bin, "wb") as dst:
            for p in (out_rv32, out_rv32_ref, out_rv32_asm):
                with open(p, "rb") as src:
                    dst.write(src.read())
                os.remove(p)


def main() -> None:
    gen_jsonl(os.path.join(OUT_DIR, "logs_structured.jsonl"))
    gen_csv(os.path.join(OUT_DIR, "events_metrics.csv"))
    gen_telemetry_floats(os.path.join(OUT_DIR, "telemetry_f32_f64.bin"))
    gen_binary_stl(os.path.join(OUT_DIR, "mesh_torus.stl"))
    gen_mcu_assets(
        os.path.join(OUT_DIR, "mcu_font_sprites_64k.bin"),
        os.path.join(OUT_DIR, "mcu_dtb_fw_128k.bin"),
    )
    gen_cross_binaries()
    for name in sorted(os.listdir(OUT_DIR)):
        p = os.path.join(OUT_DIR, name)
        print(f"  {name:28s} {os.path.getsize(p):10d} bytes")


if __name__ == "__main__":
    main()
