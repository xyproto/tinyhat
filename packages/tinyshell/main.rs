mod builtins;
mod glob;
mod parse;
mod rx;
mod shell;
mod sys;

use shell::{Ctl, Shell};

const USAGE: &str = "usage: tinyshell FILE [ARG...]
       tinyshell -c CODE [ARG...]
       tinyshell -n FILE...
";

fn finish(sh: &mut Shell, r: Result<i32, Ctl>) -> i32 {
    match r {
        Ok(st) => st,
        Err(Ctl::Exit(n)) | Err(Ctl::Return(n)) => n,
        Err(Ctl::Break) | Err(Ctl::Continue) => 0,
        Err(Ctl::Fail(n)) => {
            if let Some(m) = sh.fail_msg.take() {
                eprintln!("tinyshell: {m}");
            }
            n
        }
        Err(Ctl::Error(m)) => {
            eprintln!("tinyshell: {m}");
            1
        }
    }
}

fn main() {
    sys::default_sigpipe();
    let args: Vec<String> = std::env::args().collect();
    let code = match args.get(1).map(String::as_str) {
        None | Some("-h") | Some("--help") => {
            eprint!("{USAGE}");
            2
        }
        Some("--version") => {
            println!("tinyshell {}", env!("CARGO_PKG_VERSION"));
            0
        }
        Some("-n") => {
            let mut code = 0;
            for f in &args[2..] {
                match std::fs::read_to_string(f) {
                    Ok(t) => {
                        if let Err(e) = parse::parse(&t) {
                            eprintln!("tinyshell: {f}: {e}");
                            code = 1;
                        }
                    }
                    Err(e) => {
                        eprintln!("tinyshell: {f}: {e}");
                        code = 1;
                    }
                }
            }
            code
        }
        Some("-c") => {
            let Some(text) = args.get(2) else {
                eprint!("{USAGE}");
                std::process::exit(2);
            };
            let mut sh = Shell::new("-c");
            sh.set("args", args[3..].to_vec(), parse::Scope::Global, Some(false));
            let r = match parse::parse(text) {
                Ok(b) => sh.exec_block(&b),
                Err(e) => Err(Ctl::Error(format!("-c: {e}"))),
            };
            finish(&mut sh, r)
        }
        Some(file) => {
            let mut sh = Shell::new(file);
            sh.set("args", args[2..].to_vec(), parse::Scope::Global, Some(false));
            let r = match std::fs::read_to_string(file) {
                Ok(t) => match parse::parse(&t) {
                    Ok(b) => sh.exec_block(&b),
                    Err(e) => Err(Ctl::Error(format!("{file}: {e}"))),
                },
                Err(e) => Err(Ctl::Error(format!("{file}: {e}"))),
            };
            finish(&mut sh, r)
        }
    };
    std::process::exit(code);
}
