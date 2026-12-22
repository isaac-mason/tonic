use std::env;
use std::path::Path;
use std::process::Command;

fn run(command: &mut Command) {
    let status = command.status().unwrap();
    assert!(status.success(), "{command:?}: {status}");
}

fn main() {
    let output = env::var("OUT_DIR").unwrap();
    let project = env::var("ANSWER_PROJECT").unwrap();
    let tonic = env::var("TONIC").unwrap();
    let object = Path::new(&output).join("answer.o");
    let archive = Path::new(&output).join("libanswer.a");
    let _ = std::fs::remove_file(&archive);
    run(Command::new(&tonic)
        .args(["cc", "-target", &env::var("TONIC_TARGET").unwrap(), "-O2", "-fPIC", "-c"])
        .arg(Path::new(&project).join("answer.c"))
        .arg("-o")
        .arg(&object));
    run(Command::new(&tonic).args(["ar", "rcs"]).arg(&archive).arg(&object));
    println!("cargo:rustc-link-search=native={output}");
    println!("cargo:rustc-link-lib=static=answer");
    if env::var("CARGO_CFG_TARGET_OS").unwrap() == "linux" {
        println!("cargo:rustc-link-lib=m");
    }
}
