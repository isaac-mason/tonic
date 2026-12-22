use std::collections::HashMap;

#[link(name = "answer", kind = "static")]
#[cfg_attr(target_os = "linux", link(name = "m"))]
unsafe extern "C" {
    fn answer() -> i32;
}

fn main() {
    std::panic::set_hook(Box::new(|_| {}));
    let caught = std::thread::spawn(|| {
        std::panic::catch_unwind(|| {
            let values = HashMap::from([("answer", unsafe { answer() })]);
            std::panic::panic_any(values["answer"]);
        })
        .unwrap_err()
        .downcast::<i32>()
        .unwrap()
    })
    .join()
    .unwrap();
    println!("caught {caught}");
    assert_eq!(*caught, 42);
}
