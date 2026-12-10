use std::env;
use std::path::Path;

fn main() {
    let csrc = Path::new("csrc");
    let target_os = env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    let target_env = env::var("CARGO_CFG_TARGET_ENV").unwrap_or_default();
    let target_arch = env::var("CARGO_CFG_TARGET_ARCH").unwrap_or_default();

    let mut build = cc::Build::new();
    build
        .include(csrc)
        .std("c11")
        .warnings(false)
        .define("LZ0_VERSION", Some("\"0.9.0\""));

    if target_os == "linux" {
        build.define("_POSIX_C_SOURCE", Some("200809L"));
    } else if target_os == "macos" {
        build.define("_DARWIN_C_SOURCE", None);
    }

    let c_files = [
        "lz0_cost.c",
        "lz0_detect.c",
        "lz0_find.c",
        "lz0_sa.c",
        "lz0_bt.c",
        "lz0_parse.c",
        "lz0_emit.c",
        "lz0_decompress.c",
        "lz0_compress.c",
        "lz0_ultra.c",
        "lz0_simd.c",
    ];
    for f in c_files {
        let p = csrc.join(f);
        println!("cargo:rerun-if-changed={}", p.display());
        build.file(p);
    }

    for h in ["lz0.h", "lz0_internal.h", "lz0_find_common.h", "lz0_simd.h"] {
        println!("cargo:rerun-if-changed={}", csrc.join(h).display());
    }

    if target_env == "msvc" {
        build.define("LZ0_NO_SIMD", Some("1"));
    } else {
        let simd_asm = match target_arch.as_str() {
            "x86_64" => Some("lz0_simd_x86_64.S"),
            "aarch64" => Some("lz0_simd_arm64.S"),
            "riscv64" => Some("lz0_simd_riscv64.S"),
            _ => None,
        };
        if let Some(asm) = simd_asm {
            let p = csrc.join(asm);
            println!("cargo:rerun-if-changed={}", p.display());
            build.file(p);
        }
    }

    build.compile("lz0");
}
