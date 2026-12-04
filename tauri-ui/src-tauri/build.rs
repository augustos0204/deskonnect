// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
fn main() {
    println!("cargo:rerun-if-env-changed=DESKONNECT_SESSION_LIB_DIR");
    println!("cargo:rustc-check-cfg=cfg(native_session)");
    if let Ok(dir) = std::env::var("DESKONNECT_SESSION_LIB_DIR") {
        println!("cargo:rustc-cfg=native_session");
        println!("cargo:rustc-link-search=native={dir}");
        println!("cargo:rustc-link-lib=dylib=deskonnect-session");
        match std::env::var("CARGO_CFG_TARGET_OS").as_deref() {
            Ok("macos") => println!("cargo:rustc-link-arg=-Wl,-rpath,@loader_path"),
            Ok("linux" | "freebsd") => println!("cargo:rustc-link-arg=-Wl,-rpath,$ORIGIN"),
            _ => {}
        }
    }
    tauri_build::build()
}
