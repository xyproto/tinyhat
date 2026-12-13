use crate::glob;
use crate::parse::Scope;
use crate::rx::{Regex, expand_replacement};
use crate::shell::{Ctl, R, Shell};
use crate::sys;

const BUILTINS: &[&str] = &[
    "echo", "true", "false", "cd", "in", "flags", "pwd", "exit", "return", "break", "continue", "source", "count", "contains", "string", "math", "read", "test", "[", "defined", "default", "variables", "unset", "exec", "command", "set", "assignments", "functions", "glob", "umask", "trace",
];

pub fn is_builtin(name: &str) -> bool {
    BUILTINS.contains(&name)
}

fn out(s: &str) {
    sys::write_all(1, s.as_bytes());
}

fn err(sh: &Shell, msg: &str) -> R<i32> {
    eprintln!("tinyshell: {}: {msg}", sh.loc());
    Ok(2)
}

pub fn run(sh: &mut Shell, argv: &[String]) -> R<i32> {
    let args = &argv[1..];
    match argv[0].as_str() {
        "echo" => {
            let (nl, rest) = if args.first().map(String::as_str) == Some("-n") { (false, &args[1..]) } else { (true, args) };
            let mut s = rest.join(" ");
            if nl {
                s.push('\n');
            }
            out(&s);
            Ok(0)
        }
        "true" => Ok(0),
        "false" => Ok(1),
        "cd" => {
            let dir = match args.first() {
                Some(d) => d.clone(),
                None => sh.values("HOME")?.join(""),
            };
            match sh.chdir(&dir) {
                Ok(()) => Ok(0),
                Err(Ctl::Fail(n)) => Ok(n),
                Err(e) => Err(e),
            }
        }
        "in" => {
            if args.len() < 2 {
                return sh.error("in: give a directory and a command, or a directory and a block");
            }
            let dir = args[0].clone();
            let cmd = args[1..].to_vec();
            match sh.mkdirs(&dir).and_then(|()| sh.in_dir(&dir, |sh| sh.run_argv(cmd))) {
                Ok(st) => Ok(st),
                Err(Ctl::Fail(n)) => Ok(n),
                Err(e) => Err(e),
            }
        }
        "flags" => {
            let Some(v) = args.iter().position(|a| matches!(a.as_str(), "add" | "remove" | "replace" | "args")) else {
                return err(sh, "flags needs variable names and then add, remove, replace or args");
            };
            let (names, verb, vals) = (&args[..v], args[v].as_str(), &args[v + 1..]);
            if names.is_empty() {
                return err(sh, &format!("flags: give the variables before {verb}"));
            }
            if let Some(n) = names.iter().find(|n| !crate::parse::is_var_name(n)) {
                return err(sh, &format!("flags: {n} is not a variable name"));
            }
            let split = |vs: &[String]| -> Vec<String> { vs.iter().flat_map(|x| x.split_whitespace().map(String::from)).collect() };
            let wanted = split(vals);
            match verb {
                "replace" if vals.len() != 2 || vals[0].is_empty() => return err(sh, "flags replace needs the old text and the new text"),
                "args" if !vals.is_empty() => return err(sh, "flags args takes no values"),
                "add" | "remove" if wanted.is_empty() => return err(sh, &format!("flags {verb} needs flags")),
                _ => {}
            }
            for n in names {
                let (old, export) = match sh.get(n) {
                    Some(var) => (split(&var.vals), var.export),
                    None => (vec![], false),
                };
                if verb == "args" {
                    out(&format!("{n}={}\n", old.join(" ")));
                    continue;
                }
                let new: Vec<String> = match verb {
                    "add" => {
                        let mut f = old;
                        for w in &wanted {
                            if !f.contains(w) {
                                f.push(w.clone());
                            }
                        }
                        f
                    }
                    "remove" => old.into_iter().filter(|f| !wanted.contains(f)).collect(),
                    _ => split(&old.iter().map(|f| f.replace(&vals[0], &vals[1])).collect::<Vec<_>>()),
                };
                sh.set(n, new, crate::parse::Scope::Auto, Some(export));
            }
            Ok(0)
        }
        "pwd" => {
            out(&format!("{}\n", std::env::current_dir().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default()));
            Ok(0)
        }
        "exit" => Err(Ctl::Exit(num_arg(sh, args, sh.status)?)),
        "return" => Err(Ctl::Return(num_arg(sh, args, 0)?)),
        "break" | "continue" => {
            if sh.loops == 0 {
                return sh.error(&format!("{} outside a loop", argv[0]));
            }
            Err(if argv[0] == "break" { Ctl::Break } else { Ctl::Continue })
        }
        "source" => {
            let Some(path) = args.first() else { return sh.error("source needs a file") };
            let a = if args.len() > 1 { Some(args[1..].to_vec()) } else { None };
            sh.source(path, a)
        }
        "count" => {
            out(&format!("{}\n", args.len()));
            Ok(0)
        }
        "contains" => {
            let args = if args.first().map(String::as_str) == Some("--") { &args[1..] } else { args };
            let Some(needle) = args.first() else { return err(sh, "contains needs a value") };
            Ok(if args[1..].contains(needle) { 0 } else { 1 })
        }
        "string" => string(sh, args),
        "math" => math(sh, args),
        "read" => read(sh, args),
        "test" => test(sh, args),
        "[" => {
            if args.last().map(String::as_str) != Some("]") {
                return err(sh, "[ needs a closing ]");
            }
            test(sh, &args[..args.len() - 1])
        }
        "variables" => {
            let mut names: Vec<&String> = sh.frames.iter().flat_map(|f| f.vars.keys()).collect();
            names.sort();
            names.dedup();
            for n in names {
                out(&format!("{n}\n"));
            }
            Ok(0)
        }
        "default" => {
            let Some(name) = args.first() else {
                return err(sh, "default needs a name and its default value");
            };
            if !crate::parse::is_var_name(name) {
                return err(sh, &format!("default: {name} is not a variable name"));
            }
            if !sh.defined(name) {
                sh.set(name, args[1..].to_vec(), crate::parse::Scope::Auto, None);
            }
            Ok(0)
        }
        "defined" => {
            let (funcs, names) = if args.first().map(String::as_str) == Some("-f") { (true, &args[1..]) } else { (false, args) };
            if names.is_empty() {
                return err(sh, "defined needs a name");
            }
            let has = |sh: &Shell, n: &str| -> bool {
                if funcs {
                    return sh.funcs.contains_key(n);
                }
                match n.strip_suffix(']').and_then(|x| x.split_once('[')) {
                    Some((name, idx)) => match idx.parse::<usize>() {
                        Ok(i) => sh.defined(name) && sh.values(name).map(|v| v.len() >= i).unwrap_or(false),
                        Err(_) => false,
                    },
                    None => sh.defined(n),
                }
            };
            Ok(if names.iter().all(|n| has(sh, n)) { 0 } else { 1 })
        }
        "set" => {
            let mut scope = Scope::Auto;
            let mut export = None;
            let mut rest = args;
            while let Some(a) = rest.first() {
                match a.as_str() {
                    "-l" => scope = Scope::Local,
                    "-g" => scope = Scope::Global,
                    "-x" => export = Some(true),
                    _ => break,
                }
                rest = &rest[1..];
            }
            let Some(name) = rest.first() else { return err(sh, "set needs a variable name") };
            if !crate::parse::is_var_name(name) || matches!(name.as_str(), "status" | "here") {
                return sh.error(&format!("set: {name} is not a usable variable name"));
            }
            sh.set(name, rest[1..].to_vec(), scope, export);
            Ok(0)
        }
        "assignments" => {
            let Some(name) = args.first() else { return err(sh, "assignments needs a function name") };
            let Some(f) = sh.funcs.get(name.as_str()).cloned() else { return Ok(1) };
            let top = sh.frames.len() - 1;
            let old_file = std::mem::replace(&mut sh.frames[top].file, f.file.clone());
            let old_here = std::mem::replace(&mut sh.frames[top].here, f.here.clone());
            let line = sh.line;
            let r = sh.assignments(&f.body, &args[1..]);
            sh.frames[top].file = old_file;
            sh.frames[top].here = old_here;
            r?;
            sh.line = line;
            Ok(0)
        }
        "functions" => {
            let mut names: Vec<&String> = sh.funcs.keys().filter(|n| args.is_empty() || args.iter().any(|p| glob::matches(p, n))).collect();
            names.sort();
            let mut s = String::new();
            for n in names {
                s.push_str(n);
                s.push('\n');
            }
            out(&s);
            Ok(0)
        }
        "glob" => {
            let mut v = Vec::new();
            for p in args {
                v.extend(glob::expand(p));
            }
            print_lines(&v);
            Ok(if v.is_empty() { 1 } else { 0 })
        }
        "umask" => {
            unsafe extern "C" {
                fn umask(m: u32) -> u32;
            }
            match args.first() {
                None => {
                    let m = unsafe { umask(0o22) };
                    unsafe { umask(m) };
                    out(&format!("{m:04o}\n"));
                    Ok(0)
                }
                Some(a) => match u32::from_str_radix(a, 8) {
                    Ok(m) if m <= 0o777 => {
                        unsafe { umask(m) };
                        Ok(0)
                    }
                    _ => err(sh, &format!("umask: {a} is not an octal mode")),
                },
            }
        }
        "trace" => {
            sh.trace = args.first().map(String::as_str) != Some("off");
            Ok(0)
        }
        "unset" => {
            let (funcs, names) = if args.first().map(String::as_str) == Some("-f") { (true, &args[1..]) } else { (false, args) };
            for n in names {
                if funcs {
                    sh.funcs.remove(n.as_str());
                } else {
                    sh.unset(n);
                }
            }
            Ok(0)
        }
        "exec" => {
            if args.is_empty() {
                return Ok(0);
            }
            let Some(path) = sh.find_command(&args[0]) else {
                eprintln!("tinyshell: {}: {}: command not found", sh.loc(), args[0]);
                return Err(Ctl::Exit(127));
            };
            if sh.capturing > 0 {
                let st = sh.spawn_external(args, &[]);
                return Err(Ctl::Exit(st));
            }
            let env = sh.env();
            let e = sys::exec(&path, args, &env);
            eprintln!("tinyshell: {}: {}: {}", sh.loc(), args[0], std::io::Error::from_raw_os_error(e));
            Err(Ctl::Exit(126))
        }
        "command" => {
            if args.first().map(String::as_str) == Some("-v") {
                let mut st = 1;
                for a in &args[1..] {
                    if is_builtin(a) {
                        out(&format!("{a}\n"));
                        st = 0;
                    } else if let Some(p) = sh.find_command(a) {
                        out(&format!("{p}\n"));
                        st = 0;
                    }
                }
                return Ok(st);
            }
            if args.is_empty() {
                return Ok(0);
            }
            if is_builtin(&args[0]) {
                return run(sh, args);
            }
            Ok(sh.spawn_external(args, &[]))
        }
        _ => err(sh, "unknown builtin"),
    }
}

fn num_arg(sh: &Shell, args: &[String], default: i32) -> R<i32> {
    match args.first() {
        None => Ok(default),
        Some(a) => a.parse().or_else(|_| sh.error(&format!("{a} is not a number"))),
    }
}

fn read_line_fd0() -> Option<String> {
    let mut buf = Vec::new();
    let mut b = [0u8; 1];
    loop {
        let n = sys::read_fd(0, &mut b);
        if n <= 0 {
            if buf.is_empty() {
                return None;
            }
            break;
        }
        if b[0] == b'\n' {
            break;
        }
        buf.push(b[0]);
    }
    Some(String::from_utf8_lossy(&buf).into_owned())
}

fn read(sh: &mut Shell, args: &[String]) -> R<i32> {
    let (list, names) = if args.first().map(String::as_str) == Some("-a") { (true, &args[1..]) } else { (false, args) };
    if names.is_empty() {
        return err(sh, "read needs a variable name");
    }
    let Some(line) = read_line_fd0() else {
        for n in names {
            sh.set(n, vec![], Scope::Auto, None);
        }
        return Ok(1);
    };
    if list {
        sh.set(&names[0], line.split_whitespace().map(String::from).collect(), Scope::Auto, None);
        return Ok(0);
    }
    if names.len() == 1 {
        sh.set(&names[0], vec![line], Scope::Auto, None);
        return Ok(0);
    }
    let mut rest = line.trim_start();
    for (i, n) in names.iter().enumerate() {
        if i == names.len() - 1 {
            sh.set(n, vec![rest.trim_end().to_string()], Scope::Auto, None);
            break;
        }
        let end = rest.find([' ', '\t']).unwrap_or(rest.len());
        sh.set(n, vec![rest[..end].to_string()], Scope::Auto, None);
        rest = rest[end..].trim_start();
    }
    Ok(0)
}

fn file_test(op: &str, path: &str) -> bool {
    use std::os::unix::fs::{FileTypeExt, MetadataExt, PermissionsExt};
    let lm = std::fs::symlink_metadata(path);
    if op == "-L" || op == "-h" {
        return lm.map(|m| m.file_type().is_symlink()).unwrap_or(false);
    }
    let Ok(m) = std::fs::metadata(path) else { return false };
    let c = std::ffi::CString::new(path).unwrap_or_default();
    let access = |mode: i32| -> bool {
        unsafe extern "C" {
            fn access(p: *const std::os::raw::c_char, m: i32) -> i32;
        }
        unsafe { access(c.as_ptr(), mode) == 0 }
    };
    match op {
        "-e" => true,
        "-f" => m.is_file(),
        "-d" => m.is_dir(),
        "-s" => m.len() > 0,
        "-r" => access(4),
        "-w" => access(2),
        "-x" => access(1),
        "-b" => m.file_type().is_block_device(),
        "-c" => m.file_type().is_char_device(),
        "-p" => m.file_type().is_fifo(),
        "-S" => m.file_type().is_socket(),
        "-u" => m.permissions().mode() & 0o4000 != 0,
        "-g" => m.permissions().mode() & 0o2000 != 0,
        "-k" => m.permissions().mode() & 0o1000 != 0,
        "-O" => m.uid() == unsafe_uid(),
        _ => false,
    }
}

fn unsafe_uid() -> u32 {
    unsafe extern "C" {
        fn geteuid() -> u32;
    }
    unsafe { geteuid() }
}

const UNARY: &[&str] = &["-e", "-f", "-d", "-s", "-r", "-w", "-x", "-b", "-c", "-p", "-S", "-L", "-h", "-u", "-g", "-k", "-O", "-n", "-z"];
const BINARY: &[&str] = &["=", "==", "!=", "-eq", "-ne", "-lt", "-le", "-gt", "-ge", "-nt", "-ot", "<", ">"];

fn test_expr(a: &[String], i: &mut usize) -> Result<bool, String> {
    let mut v = test_and(a, i)?;
    while *i < a.len() && a[*i] == "-o" {
        *i += 1;
        let r = test_and(a, i)?;
        v = v || r;
    }
    Ok(v)
}

fn test_and(a: &[String], i: &mut usize) -> Result<bool, String> {
    let mut v = test_not(a, i)?;
    while *i < a.len() && a[*i] == "-a" {
        *i += 1;
        let r = test_not(a, i)?;
        v = v && r;
    }
    Ok(v)
}

fn test_not(a: &[String], i: &mut usize) -> Result<bool, String> {
    if *i < a.len() && a[*i] == "!" && a.len() - *i > 1 {
        *i += 1;
        return Ok(!test_not(a, i)?);
    }
    test_prim(a, i)
}

fn num(s: &str) -> Result<i64, String> {
    s.trim().parse().map_err(|_| format!("{s:?} is not a number"))
}

fn test_prim(a: &[String], i: &mut usize) -> Result<bool, String> {
    if *i >= a.len() {
        return Err("missing argument".into());
    }
    if a[*i] == "(" {
        *i += 1;
        let v = test_expr(a, i)?;
        if *i >= a.len() || a[*i] != ")" {
            return Err("missing )".into());
        }
        *i += 1;
        return Ok(v);
    }
    if *i + 2 < a.len() && BINARY.contains(&a[*i + 1].as_str()) {
        let (l, op, r) = (&a[*i], a[*i + 1].as_str(), &a[*i + 2]);
        *i += 3;
        return Ok(match op {
            "=" | "==" => l == r,
            "!=" => l != r,
            "<" => l < r,
            ">" => l > r,
            "-eq" => num(l)? == num(r)?,
            "-ne" => num(l)? != num(r)?,
            "-lt" => num(l)? < num(r)?,
            "-le" => num(l)? <= num(r)?,
            "-gt" => num(l)? > num(r)?,
            "-ge" => num(l)? >= num(r)?,
            "-nt" | "-ot" => {
                let t = |p: &str| std::fs::metadata(p).and_then(|m| m.modified()).ok();
                let (x, y) = (t(l), t(r));
                if op == "-nt" { x > y } else { x.is_some() && x < y }
            }
            _ => unreachable!(),
        });
    }
    if UNARY.contains(&a[*i].as_str()) && *i + 1 < a.len() {
        let (op, v) = (a[*i].as_str(), &a[*i + 1]);
        *i += 2;
        return Ok(match op {
            "-n" => !v.is_empty(),
            "-z" => v.is_empty(),
            _ => file_test(op, v),
        });
    }
    let v = !a[*i].is_empty();
    *i += 1;
    Ok(v)
}

fn test(sh: &Shell, args: &[String]) -> R<i32> {
    if args.is_empty() {
        return Ok(1);
    }
    let mut i = 0;
    match test_expr(args, &mut i) {
        Ok(v) if i == args.len() => Ok(if v { 0 } else { 1 }),
        Ok(_) => err(sh, &format!("test: unexpected {}", args[i])),
        Err(e) => err(sh, &format!("test: {e}")),
    }
}

struct Opts {
    flags: Vec<char>,
    vals: Vec<(char, String)>,
}

impl Opts {
    fn has(&self, c: char) -> bool {
        self.flags.contains(&c)
    }
    fn val(&self, c: char) -> Option<&str> {
        self.vals.iter().rev().find(|(k, _)| *k == c).map(|(_, v)| v.as_str())
    }
}

fn long_name(name: &str) -> Option<char> {
    Some(match name {
        "regex" => 'r',
        "all" => 'a',
        "quiet" => 'q',
        "ignore-case" => 'i',
        "invert" => 'v',
        "filter" => 'f',
        "no-empty" => 'n',
        "right" => 'r',
        "max" => 'm',
        "fields" => 'F',
        "groups-only" => 'g',
        "start" => 's',
        "length" => 'l',
        "count" => 'N',
        "chars" => 'c',
        "left" => 'L',
        "index" => 'x',
        "entire" => 'e',
        "style" => 'S',
        _ => return None,
    })
}

fn parse_opts(sub: &str, args: &[String], with_val: &str) -> Result<(Opts, Vec<String>), String> {
    let mut o = Opts { flags: vec![], vals: vec![] };
    let mut pos = Vec::new();
    let mut i = 0;
    while i < args.len() {
        let a = &args[i];
        if a == "--" {
            pos.extend_from_slice(&args[i + 1..]);
            return Ok((o, pos));
        }
        if let Some(name) = a.strip_prefix("--") {
            let (name, val) = match name.split_once('=') {
                Some((n, v)) => (n, Some(v.to_string())),
                None => (name, None),
            };
            let Some(c) = long_name(name) else { return Err(format!("string {sub}: unknown option --{name}")) };
            let c = if sub == "split" && c == 'F' { 'f' } else if sub == "trim" && c == 'L' { 'l' } else if sub == "repeat" && c == 'N' { 'n' } else { c };
            if with_val.contains(c) {
                let v = match val {
                    Some(v) => v,
                    None => {
                        i += 1;
                        args.get(i).cloned().ok_or(format!("string {sub}: --{name} needs a value"))?
                    }
                };
                o.vals.push((c, v));
            } else {
                o.flags.push(c);
            }
            i += 1;
            continue;
        }
        if a.len() > 1 && a.starts_with('-') && !a[1..].starts_with(|c: char| c.is_ascii_digit()) {
            let cs: Vec<char> = a[1..].chars().collect();
            let mut j = 0;
            while j < cs.len() {
                let c = cs[j];
                if with_val.contains(c) {
                    let rest: String = cs[j + 1..].iter().collect();
                    let v = if !rest.is_empty() {
                        rest
                    } else {
                        i += 1;
                        args.get(i).cloned().ok_or(format!("string {sub}: -{c} needs a value"))?
                    };
                    o.vals.push((c, v));
                    break;
                }
                o.flags.push(c);
                j += 1;
            }
            i += 1;
            continue;
        }
        pos.push(a.clone());
        i += 1;
    }
    Ok((o, pos))
}

fn input(sh: &Shell, rest: Vec<String>, skip: usize) -> Vec<String> {
    if rest.len() > skip || !sh.stdin_redirected {
        return rest.get(skip..).map(|r| r.to_vec()).unwrap_or_default();
    }
    let mut v = Vec::new();
    while let Some(l) = read_line_fd0() {
        v.push(l);
    }
    v
}

fn print_lines(v: &[String]) {
    let mut s = String::new();
    for l in v {
        s.push_str(l);
        s.push('\n');
    }
    out(&s);
}

fn regex(sh: &Shell, pat: &str, icase: bool) -> R<Regex> {
    Regex::new(pat, icase).map_err(|e| Ctl::Error(format!("{}: {e}", sh.loc())))
}

fn parse_fields(spec: &str) -> Result<Vec<usize>, String> {
    let mut v = Vec::new();
    for p in spec.split(',') {
        if let Some((a, b)) = p.split_once('-') {
            let (a, b): (usize, usize) = (a.parse().map_err(|_| "bad field")?, b.parse().map_err(|_| "bad field")?);
            v.extend(a..=b);
        } else {
            v.push(p.parse().map_err(|_| "bad field")?);
        }
    }
    Ok(v)
}

fn string(sh: &mut Shell, args: &[String]) -> R<i32> {
    let Some(sub) = args.first() else { return err(sh, "string needs a subcommand") };
    let sub = sub.as_str();
    let with_val = match sub {
        "split" => "mf",
        "sub" => "sle",
        "trim" => "c",
        "repeat" => "nm",
        "escape" => "S",
        "pad" => "wc",
        _ => "",
    };
    let (o, rest) = match parse_opts(sub, &args[1..], with_val) {
        Ok(x) => x,
        Err(e) => return err(sh, &e),
    };
    let q = o.has('q');
    let emit = |v: &[String]| {
        if !q {
            print_lines(v);
        }
    };
    match sub {
        "replace" => {
            if rest.len() < 2 {
                return err(sh, "string replace needs a pattern and a replacement");
            }
            let (pat, rep) = (&rest[0], &rest[1]);
            let all = o.has('a');
            let mut res = Vec::new();
            let mut any = false;
            let re = if o.has('r') { Some(regex(sh, pat, o.has('i'))?) } else { None };
            for s in input(sh, rest.clone(), 2) {
                let (r, n) = match &re {
                    Some(re) => {
                        let t: Vec<char> = s.chars().collect();
                        let mut outs = String::new();
                        let mut pos = 0;
                        let mut n = 0;
                        while pos <= t.len() {
                            let Some(caps) = re.find_at(&t, pos) else { break };
                            let (ms, me) = caps[0].unwrap();
                            outs.extend(&t[pos..ms]);
                            outs.push_str(&expand_replacement(rep, &t, &caps));
                            n += 1;
                            if me == ms {
                                if ms < t.len() {
                                    outs.push(t[ms]);
                                }
                                pos = ms + 1;
                            } else {
                                pos = me;
                            }
                            if !all {
                                break;
                            }
                        }
                        if pos <= t.len() {
                            outs.extend(&t[pos.min(t.len())..]);
                        }
                        (outs, n)
                    }
                    None => {
                        if pat.is_empty() {
                            (s.clone(), 0)
                        } else if o.has('i') {
                            let lower = s.to_lowercase();
                            let lp = pat.to_lowercase();
                            match lower.find(&lp) {
                                Some(p) if s.len() == lower.len() => {
                                    let mut outs = String::new();
                                    let mut start = 0;
                                    let mut n = 0;
                                    let mut p = Some(p);
                                    while let Some(q) = p {
                                        outs.push_str(&s[start..start + q]);
                                        outs.push_str(rep);
                                        start += q + lp.len();
                                        n += 1;
                                        p = if all { lower[start..].find(&lp) } else { None };
                                    }
                                    outs.push_str(&s[start..]);
                                    (outs, n)
                                }
                                _ => (s.clone(), 0),
                            }
                        } else if all {
                            (s.replace(pat.as_str(), rep), s.matches(pat.as_str()).count())
                        } else {
                            (s.replacen(pat.as_str(), rep, 1), usize::from(s.contains(pat.as_str())))
                        }
                    }
                };
                if n > 0 {
                    any = true;
                }
                if n > 0 || !o.has('f') {
                    res.push(r);
                }
            }
            emit(&res);
            Ok(if q && !any { 1 } else { 0 })
        }
        "match" => {
            if rest.is_empty() {
                return err(sh, "string match needs a pattern");
            }
            let pat = &rest[0];
            let mut res = Vec::new();
            let mut any = false;
            let inv = o.has('v');
            if o.has('r') {
                let re = regex(sh, pat, o.has('i'))?;
                for s in input(sh, rest.clone(), 1) {
                    let t: Vec<char> = s.chars().collect();
                    let mut pos = 0;
                    let mut found = false;
                    while pos <= t.len() {
                        let Some(caps) = re.find_at(&t, pos) else { break };
                        found = true;
                        if !inv {
                            for (gi, c) in caps.iter().enumerate() {
                                if gi == 0 && o.has('g') {
                                    continue;
                                }
                                if let Some((a, b)) = c {
                                    res.push(t[*a..*b].iter().collect());
                                }
                            }
                        }
                        let (ms, me) = caps[0].unwrap();
                        pos = if me == ms { me + 1 } else { me };
                        if !o.has('a') {
                            break;
                        }
                    }
                    if found != inv {
                        any = true;
                        if inv {
                            res.push(s.clone());
                        }
                    }
                }
            } else {
                let icase = o.has('i');
                let (p, entire) = if icase { (pat.to_lowercase(), true) } else { (pat.clone(), true) };
                let _ = entire;
                for s in input(sh, rest.clone(), 1) {
                    let t = if icase { s.to_lowercase() } else { s.clone() };
                    let m = glob::matches(&fish_glob(&p), &t);
                    if m != inv {
                        any = true;
                        res.push(s);
                    }
                }
            }
            emit(&res);
            Ok(if q && !any { 1 } else { 0 })
        }
        "split" | "split0" => {
            if rest.is_empty() {
                return err(sh, "string split needs a separator");
            }
            let sep = rest[0].clone();
            let max: usize = match o.val('m') {
                Some(m) => m.parse().unwrap_or(usize::MAX),
                None => usize::MAX,
            };
            let fields = match o.val('f') {
                Some(f) => match parse_fields(f) {
                    Ok(v) => Some(v),
                    Err(e) => return err(sh, &format!("string split: {e}")),
                },
                None => None,
            };
            let mut res = Vec::new();
            for s in input(sh, rest.clone(), 1) {
                let mut parts: Vec<String> = if sep.is_empty() {
                    s.chars().map(String::from).collect()
                } else if o.has('r') {
                    let mut v: Vec<String> = s.rsplitn(max.saturating_add(1), sep.as_str()).map(String::from).collect();
                    v.reverse();
                    v
                } else {
                    s.splitn(max.saturating_add(1), sep.as_str()).map(String::from).collect()
                };
                if o.has('n') {
                    parts.retain(|p| !p.is_empty());
                }
                match &fields {
                    Some(f) => {
                        for &i in f {
                            if i >= 1 && i <= parts.len() {
                                res.push(parts[i - 1].clone());
                            }
                        }
                    }
                    None => res.extend(parts),
                }
            }
            emit(&res);
            Ok(0)
        }
        "join" => {
            if rest.is_empty() {
                return err(sh, "string join needs a separator");
            }
            let items = input(sh, rest.clone(), 1);
            if !items.is_empty() && !q {
                out(&format!("{}\n", items.join(&rest[0])));
            }
            Ok(0)
        }
        "length" => {
            let v: Vec<String> = input(sh, rest, 0).iter().map(|s| s.chars().count().to_string()).collect();
            emit(&v);
            Ok(0)
        }
        "upper" | "lower" => {
            let v: Vec<String> = input(sh, rest, 0).iter().map(|s| if sub == "upper" { s.to_uppercase() } else { s.to_lowercase() }).collect();
            emit(&v);
            Ok(0)
        }
        "trim" => {
            let chars: Vec<char> = o.val('c').unwrap_or(" \t\n\r").chars().collect();
            let (l, r) = (o.has('l') || !o.has('r'), o.has('r') || !o.has('l'));
            let v: Vec<String> = input(sh, rest, 0)
                .iter()
                .map(|s| {
                    let mut t = s.as_str();
                    if l {
                        t = t.trim_start_matches(|c| chars.contains(&c));
                    }
                    if r {
                        t = t.trim_end_matches(|c| chars.contains(&c));
                    }
                    t.to_string()
                })
                .collect();
            emit(&v);
            Ok(0)
        }
        "sub" => {
            let start: i64 = o.val('s').and_then(|v| v.parse().ok()).unwrap_or(1);
            let len: Option<i64> = o.val('l').and_then(|v| v.parse().ok());
            let end: Option<i64> = o.val('e').and_then(|v| v.parse().ok());
            let v: Vec<String> = input(sh, rest, 0)
                .iter()
                .map(|s| {
                    let c: Vec<char> = s.chars().collect();
                    let n = c.len() as i64;
                    let a = if start < 0 { (n + start).max(0) } else { (start - 1).max(0) };
                    let mut b = match (len, end) {
                        (Some(l), _) => a + l,
                        (None, Some(e)) => {
                            if e < 0 {
                                n + e + 1
                            } else {
                                e
                            }
                        }
                        _ => n,
                    };
                    b = b.min(n);
                    if a >= b { String::new() } else { c[a as usize..b as usize].iter().collect() }
                })
                .collect();
            emit(&v);
            Ok(0)
        }
        "repeat" => {
            let n: usize = o.val('n').and_then(|v| v.parse().ok()).unwrap_or(1);
            let v: Vec<String> = input(sh, rest, 0).iter().map(|s| s.repeat(n)).collect();
            emit(&v);
            Ok(0)
        }
        "escape" => {
            let v: Vec<String> = input(sh, rest, 0)
                .iter()
                .map(|s| {
                    let mut t = String::new();
                    for c in s.chars() {
                        if "\\^$.|?*+()[]{}".contains(c) {
                            t.push('\\');
                        }
                        t.push(c);
                    }
                    t
                })
                .collect();
            emit(&v);
            Ok(0)
        }
        _ => err(sh, &format!("string: unknown subcommand {sub}")),
    }
}

fn fish_glob(p: &str) -> String {
    let mut s = String::new();
    for c in p.chars() {
        if c == '[' || c == ']' {
            s.push('\\');
        }
        s.push(c);
    }
    s
}

struct MathP<'a> {
    t: &'a [char],
    i: usize,
}

impl MathP<'_> {
    fn ws(&mut self) {
        while self.t.get(self.i).is_some_and(|c| c.is_whitespace()) {
            self.i += 1;
        }
    }
    fn expr(&mut self) -> Result<f64, String> {
        let mut v = self.term()?;
        loop {
            self.ws();
            match self.t.get(self.i) {
                Some('+') => {
                    self.i += 1;
                    v += self.term()?;
                }
                Some('-') => {
                    self.i += 1;
                    v -= self.term()?;
                }
                _ => return Ok(v),
            }
        }
    }
    fn term(&mut self) -> Result<f64, String> {
        let mut v = self.power()?;
        loop {
            self.ws();
            match self.t.get(self.i) {
                Some('*') | Some('x') => {
                    self.i += 1;
                    v *= self.power()?;
                }
                Some('/') => {
                    self.i += 1;
                    let d = self.power()?;
                    if d == 0.0 {
                        return Err("division by zero".into());
                    }
                    v /= d;
                }
                Some('%') => {
                    self.i += 1;
                    let d = self.power()?;
                    if d == 0.0 {
                        return Err("division by zero".into());
                    }
                    v %= d;
                }
                _ => return Ok(v),
            }
        }
    }
    fn power(&mut self) -> Result<f64, String> {
        let b = self.unary()?;
        self.ws();
        if self.t.get(self.i) == Some(&'^') {
            self.i += 1;
            let e = self.power()?;
            return Ok(b.powf(e));
        }
        Ok(b)
    }
    fn unary(&mut self) -> Result<f64, String> {
        self.ws();
        match self.t.get(self.i) {
            Some('-') => {
                self.i += 1;
                Ok(-self.unary()?)
            }
            Some('+') => {
                self.i += 1;
                self.unary()
            }
            Some('(') => {
                self.i += 1;
                let v = self.expr()?;
                self.ws();
                if self.t.get(self.i) != Some(&')') {
                    return Err("missing )".into());
                }
                self.i += 1;
                Ok(v)
            }
            Some(c) if c.is_ascii_alphabetic() => {
                let start = self.i;
                while self.t.get(self.i).is_some_and(|c| c.is_ascii_alphanumeric()) {
                    self.i += 1;
                }
                let name: String = self.t[start..self.i].iter().collect();
                self.ws();
                if self.t.get(self.i) != Some(&'(') {
                    return Err(format!("unknown name {name}"));
                }
                self.i += 1;
                let mut a = vec![self.expr()?];
                self.ws();
                while self.t.get(self.i) == Some(&',') {
                    self.i += 1;
                    a.push(self.expr()?);
                    self.ws();
                }
                if self.t.get(self.i) != Some(&')') {
                    return Err("missing )".into());
                }
                self.i += 1;
                Ok(match name.as_str() {
                    "floor" => a[0].floor(),
                    "ceil" => a[0].ceil(),
                    "round" => a[0].round(),
                    "abs" => a[0].abs(),
                    "min" => a.iter().cloned().fold(f64::INFINITY, f64::min),
                    "max" => a.iter().cloned().fold(f64::NEG_INFINITY, f64::max),
                    _ => return Err(format!("unknown function {name}")),
                })
            }
            _ => {
                let start = self.i;
                while self.t.get(self.i).is_some_and(|c| c.is_ascii_digit() || *c == '.') {
                    self.i += 1;
                }
                let s: String = self.t[start..self.i].iter().collect();
                s.parse().map_err(|_| format!("expected a number at {:?}", self.t[start..].iter().collect::<String>()))
            }
        }
    }
}

fn math(sh: &Shell, args: &[String]) -> R<i32> {
    let mut scale: Option<usize> = None;
    let mut rest = args;
    while let Some(a) = rest.first() {
        if let Some(s) = a.strip_prefix("-s").or_else(|| a.strip_prefix("--scale=")) {
            scale = s.parse().ok();
            rest = &rest[1..];
        } else {
            break;
        }
    }
    let text: Vec<char> = rest.join(" ").chars().collect();
    let mut p = MathP { t: &text, i: 0 };
    let v = match p.expr() {
        Ok(v) => v,
        Err(e) => return err(sh, &format!("math: {e}")),
    };
    p.ws();
    if p.i < text.len() {
        return err(sh, &format!("math: unexpected {:?}", text[p.i..].iter().collect::<String>()));
    }
    let s = match scale {
        Some(0) => format!("{}", v.trunc() as i64),
        Some(n) => format!("{v:.n$}"),
        None => {
            if v.fract() == 0.0 && v.abs() < 1e18 {
                format!("{}", v as i64)
            } else {
                let s = format!("{v:.6}");
                s.trim_end_matches('0').trim_end_matches('.').to_string()
            }
        }
    };
    out(&format!("{s}\n"));
    Ok(0)
}
