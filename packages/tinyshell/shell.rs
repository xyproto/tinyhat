use crate::glob;
use crate::parse::*;
use crate::sys;
use std::collections::HashMap;
use std::rc::Rc;

#[derive(Clone, Debug)]
pub struct Var {
    pub vals: Vec<String>,
    pub export: bool,
}

pub struct Func {
    pub body: Rc<Block>,
    pub file: Rc<str>,
    pub here: Rc<str>,
}

pub enum Ctl {
    Return(i32),
    Break,
    Continue,
    Exit(i32),
    Fail(i32),
    Error(String),
}

pub type R<T> = Result<T, Ctl>;

#[derive(Clone)]
pub struct Frame {
    pub vars: HashMap<String, Var>,
    pub file: Rc<str>,
    pub here: Rc<str>,
}

pub struct Shell {
    pub frames: Vec<Frame>,
    pub funcs: HashMap<String, Rc<Func>>,
    pub status: i32,
    pub line: usize,
    pub fail_msg: Option<String>,
    pub last_cmd: String,
    pub child: bool,
    pub loops: usize,
    pub soft: bool,
    pub stdin_redirected: bool,
    pub trace: bool,
    pub failure: Option<String>,
    pub capturing: u32,
}

pub fn path_like(name: &str) -> bool {
    name == "PATH" || name.ends_with("PATH") || name.ends_with("_DIRS")
}

pub fn dir_of(path: &str) -> String {
    let p = std::path::Path::new(path);
    let abs = if p.is_absolute() { p.to_path_buf() } else { std::env::current_dir().unwrap_or_default().join(p) };
    abs.parent().map(|d| d.to_string_lossy().into_owned()).unwrap_or_else(|| "/".into())
}

impl Shell {
    pub fn new(file: &str) -> Shell {
        let mut vars = HashMap::new();
        for (k, v) in std::env::vars_os() {
            let (k, v) = (k.to_string_lossy().into_owned(), v.to_string_lossy().into_owned());
            if !is_var_name(&k) {
                continue;
            }
            let vals = if path_like(&k) { v.split(':').filter(|s| !s.is_empty()).map(String::from).collect() } else { vec![v] };
            vars.insert(k, Var { vals, export: true });
        }
        if let Ok(exe) = std::env::current_exe() {
            vars.insert("TINYSHELL".into(), Var { vals: vec![exe.to_string_lossy().into_owned()], export: true });
        }
        if let Ok(cwd) = std::env::current_dir() {
            vars.insert("PWD".into(), Var { vals: vec![cwd.to_string_lossy().into_owned()], export: true });
        }
        let here: Rc<str> = dir_of(file).into();
        Shell { frames: vec![Frame { vars, file: file.into(), here }], funcs: HashMap::new(), status: 0, line: 0, fail_msg: None, last_cmd: String::new(), child: false, loops: 0, soft: false, stdin_redirected: false, trace: std::env::var_os("TINYSHELL_TRACE").is_some_and(|v| !v.is_empty()), failure: None, capturing: 0 }
    }

    pub fn loc(&self) -> String {
        let f = &self.frames.last().unwrap().file;
        format!("{}:{}", f, self.line)
    }

    pub fn error<T>(&self, msg: &str) -> R<T> {
        Err(Ctl::Error(format!("{}: {}", self.loc(), msg)))
    }

    pub fn get(&self, name: &str) -> Option<&Var> {
        let top = self.frames.len() - 1;
        self.frames[top].vars.get(name).or_else(|| if top > 0 { self.frames[0].vars.get(name) } else { None })
    }

    fn special(&self, name: &str) -> Option<Vec<String>> {
        match name {
            "status" => Some(vec![self.status.to_string()]),
            "here" => Some(vec![self.frames.last().unwrap().here.to_string()]),
            "script" => Some(vec![self.frames.last().unwrap().file.to_string()]),
            "failure" => Some(self.failure.iter().cloned().collect()),
            _ => None,
        }
    }

    pub fn values(&self, name: &str) -> R<Vec<String>> {
        if let Some(v) = self.special(name) {
            return Ok(v);
        }
        match self.get(name) {
            Some(v) => Ok(v.vals.clone()),
            None => self.error(&format!("${name} is not set")),
        }
    }

    pub fn defined(&self, name: &str) -> bool {
        self.special(name).is_some() || self.get(name).is_some()
    }

    pub fn set(&mut self, name: &str, vals: Vec<String>, scope: Scope, export: Option<bool>) {
        let top = self.frames.len() - 1;
        let fi = match scope {
            Scope::Local => top,
            Scope::Global => 0,
            Scope::Auto => {
                if self.frames[top].vars.contains_key(name) || !self.frames[0].vars.contains_key(name) {
                    top
                } else {
                    0
                }
            }
        };
        let vars = &mut self.frames[fi].vars;
        let inherited = if scope == Scope::Local && fi > 0 && !vars.contains_key(name) { self.frames[0].vars.get(name).map(|v| v.export).unwrap_or(false) } else { false };
        let vars = &mut self.frames[fi].vars;
        let e = vars.get(name).map(|v| v.export).unwrap_or(inherited);
        vars.insert(name.to_string(), Var { vals, export: export.unwrap_or(e) });
    }

    pub fn unset(&mut self, name: &str) {
        let top = self.frames.len() - 1;
        if self.frames[top].vars.remove(name).is_none() {
            self.frames[0].vars.remove(name);
        }
    }

    pub fn env(&self) -> Vec<String> {
        let mut m: HashMap<&str, &Var> = HashMap::new();
        for (k, v) in &self.frames[0].vars {
            m.insert(k, v);
        }
        let top = self.frames.len() - 1;
        if top > 0 {
            for (k, v) in &self.frames[top].vars {
                m.insert(k, v);
            }
        }
        let mut out: Vec<String> = m.into_iter().filter(|(_, v)| v.export).map(|(k, v)| format!("{}={}", k, v.vals.join(if path_like(k) { ":" } else { " " }))).collect();
        out.sort();
        out
    }

    fn index(&self, vals: Vec<String>, idx: &Index) -> R<Vec<String>> {
        let n = vals.len() as i64;
        let resolve = |i: &Idx| -> R<i64> {
            match i {
                Idx::Num(n) => Ok(*n),
                Idx::Var(v) => {
                    let vs = self.values(v)?;
                    if vs.len() != 1 {
                        return self.error(&format!("${v} used as an index must have one value"));
                    }
                    vs[0].trim().parse().or_else(|_| self.error(&format!("${v} is not a number")))
                }
            }
        };
        let norm = |i: i64| if i < 0 { n + i + 1 } else { i };
        if !idx.range {
            let i = norm(resolve(idx.from.as_ref().unwrap())?);
            if i < 1 || i > n {
                return Ok(vec![]);
            }
            return Ok(vec![vals[(i - 1) as usize].clone()]);
        }
        let a = match &idx.from {
            Some(i) => norm(resolve(i)?),
            None => 1,
        };
        let b = match &idx.to {
            Some(i) => norm(resolve(i)?),
            None => n,
        };
        let (a, b) = (a.max(1), b.min(n));
        if a > b {
            return Ok(vec![]);
        }
        Ok(vals[(a - 1) as usize..b as usize].to_vec())
    }

    fn var_values(&self, name: &str, index: &Option<Index>, count: bool, indirect: bool) -> R<Vec<String>> {
        let vals = if indirect {
            let n = self.values(name)?;
            if n.len() != 1 || !is_var_name(&n[0]) {
                return self.error(&format!("$${name} needs ${name} to be one variable name"));
            }
            self.values(&n[0])?
        } else {
            self.values(name)?
        };
        if count {
            return Ok(vec![vals.len().to_string()]);
        }
        match index {
            Some(idx) => self.index(vals, idx),
            None => Ok(vals),
        }
    }

    fn part_values(&mut self, part: &Part, pattern: bool) -> R<Vec<(String, String, bool)>> {
        Ok(match part {
            Part::Lit(s) if pattern => vec![(s.clone(), s.clone(), true)],
            Part::Lit(s) => vec![(s.clone(), glob::star_only(s), s.contains('*'))],
            Part::Quoted(s) => vec![(s.clone(), glob::escape(s), false)],
            Part::Var { name, index, count, indirect } => self.var_values(name, index, *count, *indirect)?.into_iter().map(|v| (v.clone(), glob::escape(&v), false)).collect(),
            Part::Sub(body, text) => {
                let out = self.capture(body, text)?;
                lines(&out).into_iter().map(|v| (v.clone(), glob::escape(&v), false)).collect()
            }
            Part::Dq(inner) => {
                let s = self.dq_string(inner)?;
                vec![(s.clone(), glob::escape(&s), false)]
            }
            Part::Brace(alts) => {
                let mut out = Vec::new();
                for w in alts {
                    out.extend(self.word_values(w, pattern)?);
                }
                out
            }
        })
    }

    pub fn dq_string(&mut self, inner: &[Part]) -> R<String> {
        let mut s = String::new();
        for p in inner {
            match p {
                Part::Quoted(t) | Part::Lit(t) => s.push_str(t),
                Part::Var { name, index, count, indirect } => s.push_str(&self.var_values(name, index, *count, *indirect)?.join(" ")),
                Part::Sub(body, text) => {
                    let out = self.capture(body, text)?;
                    s.push_str(out.trim_end_matches('\n'));
                }
                _ => {}
            }
        }
        Ok(s)
    }

    fn word_values(&mut self, w: &Word, pattern: bool) -> R<Vec<(String, String, bool)>> {
        let mut acc = vec![(String::new(), String::new(), false)];
        for p in &w.parts {
            let vals = self.part_values(p, pattern)?;
            let mut next = Vec::with_capacity(acc.len() * vals.len());
            for (a, ap, ag) in &acc {
                for (v, vp, vg) in &vals {
                    next.push((format!("{a}{v}"), format!("{ap}{vp}"), *ag || *vg));
                }
            }
            acc = next;
            if acc.is_empty() {
                break;
            }
        }
        Ok(acc)
    }

    pub fn expand(&mut self, words: &[Word], strict_glob: bool) -> R<Vec<String>> {
        let mut out = Vec::new();
        for w in words {
            for (text, pat, g) in self.word_values(w, false)? {
                if g {
                    let m = glob::expand(&pat);
                    if m.is_empty() && strict_glob {
                        return self.error(&format!("no files match {pat}"));
                    }
                    out.extend(m);
                } else {
                    out.push(text);
                }
            }
        }
        Ok(out)
    }

    pub fn expand_one(&mut self, w: &Word, what: &str) -> R<String> {
        let v = self.expand(std::slice::from_ref(w), true)?;
        if v.len() != 1 {
            return self.error(&format!("{what} must be one word, got {}", v.len()));
        }
        Ok(v.into_iter().next().unwrap())
    }

    pub fn capture(&mut self, body: &Rc<Block>, text: &str) -> R<String> {
        if let Some(out) = self.capture_here(body) {
            let (st, out) = out;
            if st != 0 {
                self.last_cmd = text.to_string();
                self.status = st;
                return Err(Ctl::Fail(st));
            }
            return Ok(out);
        }
        let Some((r, w)) = sys::make_pipe() else { return self.error("pipe failed") };
        let pid = sys::spawn();
        if pid < 0 {
            return self.error("fork failed");
        }
        if pid == 0 {
            sys::close_fd(r);
            sys::dup_to(w, 1);
            sys::close_fd(w);
            self.child = true;
            let st = self.run_child(body);
            sys::exit_now(st);
        }
        sys::close_fd(w);
        let mut out = Vec::new();
        let mut buf = [0u8; 65536];
        loop {
            let n = sys::read_fd(r, &mut buf);
            if n <= 0 {
                break;
            }
            out.extend_from_slice(&buf[..n as usize]);
        }
        sys::close_fd(r);
        let st = sys::wait_pid(pid);
        if st != 0 {
            self.last_cmd = text.to_string();
            self.status = st;
            return Err(Ctl::Fail(st));
        }
        Ok(String::from_utf8_lossy(&out).into_owned())
    }

    fn capture_here(&mut self, body: &Block) -> Option<(i32, String)> {
        let saved_out = sys::dup_fd(1);
        if saved_out < 0 {
            return None;
        }
        let mem = sys::mem_file();
        if mem < 0 || !sys::dup_to(mem, 1) {
            sys::close_fd(saved_out);
            if mem >= 0 {
                sys::close_fd(mem);
            }
            return None;
        }
        let frames = self.frames.clone();
        let funcs = self.funcs.clone();
        let (status, line, loops, soft, stdin_redirected, trace) = (self.status, self.line, self.loops, self.soft, self.stdin_redirected, self.trace);
        let (fail_msg, last_cmd, failure) = (self.fail_msg.take(), std::mem::take(&mut self.last_cmd), self.failure.clone());
        let cwd = std::env::current_dir().ok();
        let mask = sys::get_umask();
        self.capturing += 1;
        let st = self.run_child(body);
        self.capturing -= 1;
        sys::dup_to(saved_out, 1);
        sys::close_fd(saved_out);
        self.frames = frames;
        self.funcs = funcs;
        (self.status, self.line, self.loops, self.soft, self.stdin_redirected, self.trace) = (status, line, loops, soft, stdin_redirected, trace);
        (self.fail_msg, self.last_cmd, self.failure) = (fail_msg, last_cmd, failure);
        if let Some(c) = cwd {
            if std::env::current_dir().ok().as_ref() != Some(&c) {
                let _ = std::env::set_current_dir(&c);
            }
        }
        sys::set_umask(mask);
        let mut out = Vec::new();
        if sys::rewind(mem) {
            let mut buf = [0u8; 65536];
            loop {
                let n = sys::read_fd(mem, &mut buf);
                if n <= 0 {
                    break;
                }
                out.extend_from_slice(&buf[..n as usize]);
            }
        }
        sys::close_fd(mem);
        Some((st, String::from_utf8_lossy(&out).into_owned()))
    }

    pub fn run_child(&mut self, body: &Block) -> i32 {
        match self.exec_block(body) {
            Ok(st) => st,
            Err(Ctl::Return(n)) | Err(Ctl::Exit(n)) | Err(Ctl::Fail(n)) => n,
            Err(Ctl::Break) | Err(Ctl::Continue) => 0,
            Err(Ctl::Error(m)) => {
                eprintln!("tinyshell: {m}");
                1
            }
        }
    }

    pub fn exec_block(&mut self, b: &Block) -> R<i32> {
        let mut st = 0;
        for line in b {
            st = self.exec_line(line)?;
        }
        Ok(st)
    }

    fn exec_line(&mut self, line: &Line) -> R<i32> {
        self.line = line.line;
        if self.trace {
            eprintln!("+ {}:{}: {}", self.frames.last().unwrap().file, line.line, line.text.lines().next().unwrap_or(""));
        }
        let r = self.exec_andor(&line.body);
        let st = match r {
            Ok(st) => st,
            Err(Ctl::Fail(st)) => st,
            Err(e) => return Err(e),
        };
        self.status = st;
        if st != 0 && !self.soft {
            if self.fail_msg.is_none() {
                let cmd = if self.last_cmd.is_empty() { line.text.clone() } else { self.last_cmd.clone() };
                let cmd: String = cmd.chars().take(120).collect();
                self.fail_msg = Some(format!("{}:{}: {} failed with status {}", self.frames.last().unwrap().file, line.line, cmd, st));
            }
            return Err(Ctl::Fail(st));
        }
        Ok(0)
    }

    fn consume_failure(&mut self) {
        if let Some(m) = self.fail_msg.take() {
            self.failure = Some(m);
        } else if !self.last_cmd.is_empty() && self.status != 0 {
            self.failure = Some(format!("{}:{}: {} failed with status {}", self.frames.last().unwrap().file, self.line, self.last_cmd, self.status));
        }
    }

    pub fn cond(&mut self, ao: &AndOr) -> R<bool> {
        let line = self.line;
        let r = self.exec_andor(ao);
        self.line = line;
        let st = match r {
            Ok(st) => st,
            Err(Ctl::Fail(st)) => st,
            Err(e) => return Err(e),
        };
        self.fail_msg = None;
        self.last_cmd.clear();
        self.status = st;
        Ok(st == 0)
    }

    fn exec_andor(&mut self, ao: &AndOr) -> R<i32> {
        self.soft = false;
        let mut st = self.exec_pipeline(&ao.first)?;
        let mut last = 0;
        for (i, (and, p)) in ao.rest.iter().enumerate() {
            if (*and && st != 0) || (!*and && st == 0) {
                continue;
            }
            if !*and {
                self.consume_failure();
            }
            st = self.exec_pipeline(p)?;
            last = i + 1;
        }
        self.soft = st != 0 && last < ao.rest.len();
        if self.soft {
            self.consume_failure();
        }
        Ok(st)
    }

    fn exec_pipeline(&mut self, p: &Pipeline) -> R<i32> {
        self.last_cmd.clear();
        let st = if p.elems.len() == 1 {
            match self.exec_elem(&p.elems[0]) {
                Ok(st) => st,
                Err(Ctl::Fail(st)) => st,
                Err(e) => return Err(e),
            }
        } else {
            self.exec_multi(&p.elems)?
        };
        self.status = st;
        if p.neg {
            self.fail_msg = None;
            self.last_cmd.clear();
            return Ok(if st == 0 { 1 } else { 0 });
        }
        Ok(st)
    }

    fn exec_multi(&mut self, elems: &[Elem]) -> R<i32> {
        let n = elems.len();
        let mut pids: Vec<(i32, String)> = Vec::new();
        let mut prev_r: Option<i32> = None;
        let mut last_st = 0;
        for (i, e) in elems.iter().enumerate() {
            let last = i == n - 1;
            let pipe = if last { None } else { sys::make_pipe() };
            if !last && pipe.is_none() {
                return self.error("pipe failed");
            }
            if last {
                let saved = sys::dup_fd(0);
                if let Some(r) = prev_r {
                    sys::dup_to(r, 0);
                    sys::close_fd(r);
                }
                let old = std::mem::replace(&mut self.stdin_redirected, true);
                let r = self.exec_elem(e);
                self.stdin_redirected = old;
                sys::dup_to(saved, 0);
                sys::close_fd(saved);
                last_st = match r {
                    Ok(st) => st,
                    Err(Ctl::Fail(st)) => st,
                    Err(e) => {
                        for (pid, _) in pids {
                            sys::wait_pid(pid);
                        }
                        return Err(e);
                    }
                };
                break;
            }
            let (r, w) = pipe.unwrap();
            let pid = sys::spawn();
            if pid == 0 {
                sys::close_fd(r);
                if let Some(pr) = prev_r {
                    sys::dup_to(pr, 0);
                    sys::close_fd(pr);
                    self.stdin_redirected = true;
                }
                sys::dup_to(w, 1);
                sys::close_fd(w);
                self.child = true;
                let st = match self.exec_elem_exec(e) {
                    Ok(st) => st,
                    Err(Ctl::Return(n)) | Err(Ctl::Exit(n)) | Err(Ctl::Fail(n)) => n,
                    Err(Ctl::Break) | Err(Ctl::Continue) => 0,
                    Err(Ctl::Error(m)) => {
                        eprintln!("tinyshell: {m}");
                        1
                    }
                };
                sys::exit_now(st);
            }
            sys::close_fd(w);
            if let Some(pr) = prev_r {
                sys::close_fd(pr);
            }
            prev_r = Some(r);
            pids.push((pid, elems_name(e)));
        }
        let mut st = last_st;
        let last_name = self.last_cmd.clone();
        let mut failed = None;
        for (pid, name) in pids {
            let s = sys::wait_pid(pid);
            if s != 0 && s != 141 && failed.is_none() {
                failed = Some((s, name));
            }
        }
        if st == 0 {
            if let Some((s, name)) = failed {
                st = s;
                self.last_cmd = name;
            }
        } else {
            self.last_cmd = last_name;
        }
        Ok(st)
    }

    fn exec_elem_exec(&mut self, e: &Elem) -> R<i32> {
        if let Stmt::Simple(words) = &e.stmt
            && words.first().and_then(env_prefix).is_none()
        {
            let argv = self.expand(words, true)?;
            if let Some(name) = argv.first() {
                if !self.funcs.contains_key(name.as_str()) && !crate::builtins::is_builtin(name) {
                    self.apply_redirs_child(&e.redirs)?;
                    let code = self.exec_external(&argv);
                    sys::exit_now(code);
                }
            }
        }
        self.exec_elem(e)
    }

    fn redir_targets(&mut self, redirs: &[Redir]) -> R<Vec<(i32, RKind, String)>> {
        let mut out = Vec::new();
        for r in redirs {
            let t = match &r.target {
                Some(w) => self.expand_one(w, "a redirection target")?,
                None => String::new(),
            };
            out.push((r.fd, r.kind, t));
        }
        Ok(out)
    }

    fn open_redirs(&self, targets: &[(i32, RKind, String)]) -> R<Vec<(i32, i32)>> {
        let mut out = Vec::new();
        for (fd, kind, t) in targets {
            match kind {
                RKind::Dup(src) => out.push((*fd, -(*src) - 1)),
                RKind::Here => {
                    let Some((r, w)) = sys::make_pipe() else { return self.error("pipe failed") };
                    let pid = sys::spawn();
                    if pid == 0 {
                        sys::close_fd(r);
                        sys::write_all(w, format!("{t}\n").as_bytes());
                        sys::exit_now(0);
                    }
                    sys::close_fd(w);
                    out.push((*fd, r));
                }
                _ => {
                    let flags = match kind {
                        RKind::In => sys::O_RDONLY,
                        RKind::Out | RKind::Both => sys::O_WRONLY | sys::O_CREAT | sys::O_TRUNC,
                        _ => sys::O_WRONLY | sys::O_CREAT | sys::O_APPEND,
                    };
                    let f = sys::open_file(t, flags);
                    if f < 0 {
                        for (_, f) in &out {
                            if *f >= 0 {
                                sys::close_fd(*f);
                            }
                        }
                        return self.error(&format!("cannot open {t}: {}", std::io::Error::last_os_error()));
                    }
                    if matches!(kind, RKind::Both | RKind::BothAppend) {
                        out.push((1, f));
                        out.push((2, -2));
                    } else {
                        out.push((*fd, f));
                    }
                }
            }
        }
        Ok(out)
    }

    fn apply_redirs_child(&mut self, redirs: &[Redir]) -> R<()> {
        let t = self.redir_targets(redirs)?;
        for (fd, f) in self.open_redirs(&t)? {
            if f >= 0 {
                sys::dup_to(f, fd);
                sys::close_fd(f);
            } else {
                sys::dup_to(-f - 1, fd);
            }
        }
        Ok(())
    }

    pub fn exec_elem(&mut self, e: &Elem) -> R<i32> {
        if e.redirs.is_empty() {
            return self.exec_stmt(&e.stmt);
        }
        if let Stmt::Simple(words) = &e.stmt
            && words.first().and_then(env_prefix).is_none()
        {
            let argv = self.expand(words, true)?;
            if let Some(name) = argv.first() {
                if !self.funcs.contains_key(name.as_str()) && !crate::builtins::is_builtin(name) {
                    let t = self.redir_targets(&e.redirs)?;
                    let opened = self.open_redirs(&t)?;
                    let st = self.spawn_external(&argv, &opened);
                    if st != 0 {
                        self.last_cmd = argv.join(" ");
                    }
                    return Ok(st);
                }
            }
            let t = self.redir_targets(&e.redirs)?;
            let opened = self.open_redirs(&t)?;
            let saved = self.push_redirs(&opened);
            let r = self.run_argv(argv);
            self.pop_redirs(saved);
            return r;
        }
        let t = self.redir_targets(&e.redirs)?;
        let opened = self.open_redirs(&t)?;
        let saved = self.push_redirs(&opened);
        let r = self.exec_stmt(&e.stmt);
        self.pop_redirs(saved);
        r
    }

    fn push_redirs(&mut self, opened: &[(i32, i32)]) -> Vec<(i32, i32)> {
        let mut saved = Vec::new();
        if opened.iter().any(|(fd, _)| *fd == 0) {
            saved.push((-1, i32::from(self.stdin_redirected)));
            self.stdin_redirected = true;
        }
        for (fd, f) in opened {
            saved.push((*fd, sys::dup_fd(*fd)));
            if *f >= 0 {
                sys::dup_to(*f, *fd);
                sys::close_fd(*f);
            } else {
                sys::dup_to(-f - 1, *fd);
            }
        }
        saved
    }

    fn pop_redirs(&mut self, saved: Vec<(i32, i32)>) {
        for (fd, s) in saved.into_iter().rev() {
            if fd == -1 {
                self.stdin_redirected = s == 1;
            } else if s >= 0 {
                sys::dup_to(s, fd);
                sys::close_fd(s);
            } else {
                sys::close_fd(fd);
            }
        }
    }

    fn exec_stmt(&mut self, s: &Stmt) -> R<i32> {
        match s {
            Stmt::Simple(words) => {
                let n = words.iter().take_while(|w| env_prefix(w).is_some()).count();
                if n == 0 {
                    let argv = self.expand(words, true)?;
                    return self.run_argv(argv);
                }
                let mut saved = Vec::new();
                let mut vals = Vec::new();
                for w in &words[..n] {
                    let name = env_prefix(w).unwrap();
                    let mut w2 = w.clone();
                    if let Some(Part::Lit(t)) = w2.parts.first_mut() {
                        *t = t[name.len() + 1..].to_string();
                    }
                    let v = self.expand(std::slice::from_ref(&w2), false)?.join(" ");
                    vals.push((name, v));
                }
                let argv = self.expand(&words[n..], true)?;
                for (name, v) in vals {
                    for i in 0..self.frames.len() {
                        if i == 0 || self.frames[i].vars.contains_key(&name) {
                            saved.push((i, name.clone(), self.frames[i].vars.get(&name).cloned()));
                            self.frames[i].vars.insert(name.clone(), Var { vals: vec![v.clone()], export: true });
                        }
                    }
                }
                let r = self.run_argv(argv);
                for (i, name, old) in saved.into_iter().rev() {
                    if i >= self.frames.len() {
                        continue;
                    }
                    match old {
                        Some(v) => {
                            self.frames[i].vars.insert(name, v);
                        }
                        None => {
                            self.frames[i].vars.remove(&name);
                        }
                    }
                }
                r
            }
            Stmt::Assign { scope, export, name, append, values } => {
                if matches!(name.as_str(), "status" | "here") {
                    return self.error(&format!("${name} is read-only"));
                }
                match values {
                    None => {
                        let vals = match self.get(name) {
                            Some(v) => v.vals.clone(),
                            None => return self.error(&format!("cannot export ${name}: it is not set")),
                        };
                        self.set(name, vals, *scope, Some(true));
                    }
                    Some(ws) => {
                        let mut vals = self.expand(ws, false)?;
                        if *append {
                            let mut old = if self.defined(name) { self.values(name)? } else { vec![] };
                            old.append(&mut vals);
                            vals = old;
                        }
                        self.set(name, vals, *scope, if *export { Some(true) } else { None });
                    }
                }
                Ok(0)
            }
            Stmt::If { arms, other } => {
                for (c, body) in arms {
                    if self.cond(c)? {
                        return self.exec_block(body);
                    }
                }
                match other {
                    Some(b) => self.exec_block(b),
                    None => Ok(0),
                }
            }
            Stmt::While { cond, body } => {
                self.loops += 1;
                let r = (|| {
                    while self.cond(cond)? {
                        match self.exec_block(body) {
                            Ok(_) | Err(Ctl::Continue) => {}
                            Err(Ctl::Break) => break,
                            Err(e) => return Err(e),
                        }
                    }
                    Ok(0)
                })();
                self.loops -= 1;
                r
            }
            Stmt::For { var, items, body } => {
                let vals = self.expand(items, false)?;
                self.loops += 1;
                let r = (|| {
                    for v in vals {
                        self.set(var, vec![v], Scope::Auto, None);
                        match self.exec_block(body) {
                            Ok(_) | Err(Ctl::Continue) => {}
                            Err(Ctl::Break) => break,
                            Err(e) => return Err(e),
                        }
                    }
                    Ok(0)
                })();
                self.loops -= 1;
                r
            }
            Stmt::Match { subject, arms } => {
                let v = self.expand(std::slice::from_ref(subject), false)?;
                let v = v.join(" ");
                for (pats, body) in arms {
                    for p in pats {
                        for (_, pat, _) in self.word_values(p, true)? {
                            if glob::matches(&pat, &v) {
                                return self.exec_block(body);
                            }
                        }
                    }
                }
                Ok(0)
            }
            Stmt::Func { name, body } => {
                let fr = self.frames.last().unwrap();
                let f = Func { body: body.clone(), file: fr.file.clone(), here: fr.here.clone() };
                self.funcs.insert(name.clone(), Rc::new(f));
                Ok(0)
            }
            Stmt::Group(b) => self.exec_block(b),
            Stmt::CdBlock(w, b, create) => {
                let dir = self.expand_one(w, if *create { "the in directory" } else { "the cd directory" })?;
                if *create {
                    self.mkdirs(&dir)?;
                }
                self.in_dir(&dir, |sh| sh.exec_block(b))
            }
        }
    }

    pub fn assignments(&mut self, b: &Block, names: &[String]) -> R<()> {
        for line in b {
            if !line.body.rest.is_empty() || line.body.first.neg || line.body.first.elems.len() != 1 {
                continue;
            }
            self.line = line.line;
            match &line.body.first.elems[0].stmt {
                Stmt::Assign { values: Some(ws), name, append, export, .. } => {
                    if !names.is_empty() && !names.contains(name) {
                        continue;
                    }
                    let mut vals = self.expand(ws, false)?;
                    if *append {
                        let mut old = if self.defined(name) { self.values(name)? } else { vec![] };
                        old.append(&mut vals);
                        vals = old;
                    }
                    self.set(name, vals, Scope::Local, if *export { Some(true) } else { None });
                }
                Stmt::If { arms, other } => {
                    let mut done = false;
                    for (c, body) in arms {
                        if self.cond(c)? {
                            self.assignments(body, names)?;
                            done = true;
                            break;
                        }
                    }
                    if !done {
                        if let Some(o) = other {
                            self.assignments(o, names)?;
                        }
                    }
                }
                Stmt::Match { subject, arms } => {
                    let v = self.expand(std::slice::from_ref(subject), false)?.join(" ");
                    'arms: for (pats, body) in arms {
                        for p in pats {
                            for (_, pat, _) in self.word_values(p, true)? {
                                if glob::matches(&pat, &v) {
                                    self.assignments(body, names)?;
                                    break 'arms;
                                }
                            }
                        }
                    }
                }
                _ => {}
            }
        }
        Ok(())
    }

    pub fn mkdirs(&mut self, dir: &str) -> R<()> {
        if let Err(e) = std::fs::create_dir_all(dir) {
            self.last_cmd = format!("in {dir}");
            eprintln!("tinyshell: {}: in {dir}: {e}", self.loc());
            return Err(Ctl::Fail(1));
        }
        Ok(())
    }

    pub fn in_dir<T>(&mut self, dir: &str, f: impl FnOnce(&mut Self) -> R<T>) -> R<T> {
        let old = std::env::current_dir().map_err(|e| Ctl::Error(format!("{}: {e}", self.loc())))?;
        let oldpwd = self.get("PWD").cloned();
        self.chdir(dir)?;
        let r = f(self);
        let _ = std::env::set_current_dir(&old);
        if let Some(v) = oldpwd {
            self.set("PWD", v.vals, Scope::Global, Some(true));
        }
        r
    }

    pub fn chdir(&mut self, dir: &str) -> R<()> {
        if let Err(e) = std::env::set_current_dir(dir) {
            self.last_cmd = format!("cd {dir}");
            eprintln!("tinyshell: {}: cd {dir}: {e}", self.loc());
            return Err(Ctl::Fail(1));
        }
        let cwd = std::env::current_dir().map(|p| p.to_string_lossy().into_owned()).unwrap_or_else(|_| dir.to_string());
        self.set("PWD", vec![cwd], Scope::Global, Some(true));
        Ok(())
    }

    pub fn run_argv(&mut self, argv: Vec<String>) -> R<i32> {
        let Some(name) = argv.first().cloned() else { return Ok(0) };
        if let Some(f) = self.funcs.get(&name).cloned() {
            let st = self.call(&f, argv[1..].to_vec())?;
            if st != 0 && self.last_cmd.is_empty() {
                self.last_cmd = name;
            }
            return Ok(st);
        }
        if crate::builtins::is_builtin(&name) {
            let st = crate::builtins::run(self, &argv)?;
            if st != 0 {
                self.last_cmd = argv.join(" ");
            }
            return Ok(st);
        }
        let st = self.spawn_external(&argv, &[]);
        if st != 0 {
            self.last_cmd = argv.join(" ");
        }
        Ok(st)
    }

    pub fn call(&mut self, f: &Rc<Func>, args: Vec<String>) -> R<i32> {
        if self.frames.len() > 1000 {
            return self.error("too much recursion");
        }
        let mut vars = HashMap::new();
        vars.insert("args".to_string(), Var { vals: args, export: false });
        self.frames.push(Frame { vars, file: f.file.clone(), here: f.here.clone() });
        let line = self.line;
        let loops = std::mem::replace(&mut self.loops, 0);
        let r = self.exec_block(&f.body);
        self.loops = loops;
        self.frames.pop();
        self.line = line;
        match r {
            Ok(st) => Ok(st),
            Err(Ctl::Return(n)) => {
                if n == 0 {
                    self.fail_msg = None;
                }
                Ok(n)
            }
            Err(Ctl::Fail(n)) => Ok(n),
            Err(Ctl::Break) | Err(Ctl::Continue) => Ok(0),
            Err(e) => Err(e),
        }
    }

    pub fn find_command(&self, name: &str) -> Option<String> {
        if name.contains('/') {
            return Some(name.to_string());
        }
        let path = self.get("PATH").map(|v| v.vals.clone()).unwrap_or_else(|| vec!["/usr/bin".into(), "/bin".into()]);
        for d in path {
            let p = format!("{}/{}", if d.is_empty() { "." } else { &d }, name);
            if let Ok(m) = std::fs::metadata(&p) {
                use std::os::unix::fs::PermissionsExt;
                if m.is_file() && m.permissions().mode() & 0o111 != 0 {
                    return Some(p);
                }
            }
        }
        None
    }

    fn exec_external(&mut self, argv: &[String]) -> i32 {
        let Some(path) = self.find_command(&argv[0]) else {
            eprintln!("tinyshell: {}: {}: command not found", self.loc(), argv[0]);
            return 127;
        };
        let env = self.env();
        let err = sys::exec(&path, argv, &env);
        eprintln!("tinyshell: {}: {}: {}", self.loc(), argv[0], std::io::Error::from_raw_os_error(err));
        if err == 2 { 127 } else { 126 }
    }

    pub fn spawn_external(&mut self, argv: &[String], opened: &[(i32, i32)]) -> i32 {
        let pid = sys::spawn();
        if pid < 0 {
            eprintln!("tinyshell: {}: fork failed", self.loc());
            return 126;
        }
        if pid == 0 {
            for (fd, f) in opened {
                if *f >= 0 {
                    sys::dup_to(*f, *fd);
                    sys::close_fd(*f);
                } else {
                    sys::dup_to(-f - 1, *fd);
                }
            }
            let code = self.exec_external(argv);
            sys::exit_now(code);
        }
        for (_, f) in opened {
            if *f >= 0 {
                sys::close_fd(*f);
            }
        }
        sys::wait_pid(pid)
    }

    pub fn source(&mut self, path: &str, args: Option<Vec<String>>) -> R<i32> {
        let text = match std::fs::read_to_string(path) {
            Ok(t) => t,
            Err(e) => return self.error(&format!("cannot read {path}: {e}")),
        };
        let block = match parse(&text) {
            Ok(b) => b,
            Err(e) => return Err(Ctl::Error(format!("{path}: {e}"))),
        };
        let upper = self.frames.split_off(1);
        let r = self.source_top(path, block, args);
        self.frames.extend(upper);
        r
    }

    fn source_top(&mut self, path: &str, block: Block, args: Option<Vec<String>>) -> R<i32> {
        let top = self.frames.len() - 1;
        let old_file = std::mem::replace(&mut self.frames[top].file, path.into());
        let old_here = std::mem::replace(&mut self.frames[top].here, dir_of(path).into());
        let old_args = match args {
            Some(a) => Some(self.frames[top].vars.insert("args".into(), Var { vals: a, export: false })),
            None => None,
        };
        let line = self.line;
        let r = self.exec_block(&block);
        self.line = line;
        let top = self.frames.len() - 1;
        self.frames[top].file = old_file;
        self.frames[top].here = old_here;
        if let Some(old) = old_args {
            match old {
                Some(v) => {
                    self.frames[top].vars.insert("args".into(), v);
                }
                None => {
                    self.frames[top].vars.remove("args");
                }
            }
        }
        r
    }
}

fn elems_name(e: &Elem) -> String {
    match &e.stmt {
        Stmt::Simple(w) => w.first().and_then(|w| w.plain()).unwrap_or("command").to_string(),
        _ => "pipeline".to_string(),
    }
}

pub fn lines(s: &str) -> Vec<String> {
    let s = s.strip_suffix('\n').unwrap_or(s);
    if s.is_empty() {
        return vec![];
    }
    s.split('\n').map(String::from).collect()
}
