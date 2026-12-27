//! Hands the engine the key of KLIPY, from the environment or the file klipy.key beside this one. A build without a key
//! offers no GIFs

use std::{env, fs, path::Path};

fn main() {
	let file = Path::new(env!("CARGO_MANIFEST_DIR")).join("klipy.key");
	let key = env::var("KLIPY_KEY").or_else(|_| fs::read_to_string(&file)).unwrap_or_default();

	println!("cargo::rerun-if-env-changed=KLIPY_KEY");
	println!("cargo::rerun-if-changed=build.rs");
	// Cargo would build again each time for a file that is not there
	if file.exists() {
		println!("cargo::rerun-if-changed={}", file.display());
	}
	if !key.trim().is_empty() {
		println!("cargo::rustc-env=KLIPY_KEY={}", key.trim());
	}
}
