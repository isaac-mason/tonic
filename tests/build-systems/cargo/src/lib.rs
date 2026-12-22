unsafe extern "C" {
    fn answer() -> i32;
}

#[no_mangle]
pub extern "C" fn answer_from_rust() -> i32 {
    std::panic::catch_unwind(|| unsafe { answer() }).unwrap_or(-1)
}
