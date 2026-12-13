use crate::parse::*;
use std::collections::{BTreeMap, HashSet};
use std::rc::Rc;

const SPECIAL: &[&str] = &["status", "here", "script", "failure", "args", "PATH", "HOME", "PWD", "USER", "LANG", "TERM", "SHELL"];

#[derive(Default)]
struct Info {
    set: HashSet<String>,
    guarded: HashSet<String>,
    reads: BTreeMap<String, (String, usize)>,
    in_sub: HashSet<String>,
    funcs: Vec<(String, String, Rc<Block>)>,
}

struct Walker<'a> {
    info: &'a mut Info,
    consts: &'a BTreeMap<String, String>,
    file: String,
    here: String,
    depth: usize,
    problems: Vec<String>,
}

fn literal(w: &Word, here: &str) -> Option<String> {
    let mut out = String::new();
    for p in &w.parts {
        match p {
            Part::Lit(s) | Part::Quoted(s) => out.push_str(s),
            Part::Var { name, index: None, count: false, indirect: false } if name == "here" => out.push_str(here),
            Part::Dq(inner) => out.push_str(&literal(&Word { parts: inner.clone() }, here)?),
            _ => return None,
        }
    }
    Some(out)
}

fn plain_args(words: &[Word]) -> Vec<String> {
    words.iter().filter_map(|w| match w.parts.as_slice() {
        [Part::Lit(s)] | [Part::Quoted(s)] => Some(s.clone()),
        _ => None,
    }).collect()
}

impl Walker<'_> {
    fn block(&mut self, b: &Block, in_sub: bool) {
        for l in b {
            self.andor(&l.body, l.line, in_sub);
        }
    }

    fn andor(&mut self, a: &AndOr, line: usize, in_sub: bool) {
        self.pipeline(&a.first, line, in_sub);
        for (_, p) in &a.rest {
            self.pipeline(p, line, in_sub);
        }
    }

    fn pipeline(&mut self, p: &Pipeline, line: usize, in_sub: bool) {
        for e in &p.elems {
            self.stmt(&e.stmt, line, in_sub);
            for r in &e.redirs {
                if let Some(w) = &r.target {
                    self.word(w, line);
                }
            }
        }
    }

    fn read(&mut self, name: &str, line: usize) {
        self.info.reads.entry(name.to_string()).or_insert((self.file.clone(), line));
    }

    fn word(&mut self, w: &Word, line: usize) {
        self.parts(&w.parts, line);
    }

    fn parts(&mut self, parts: &[Part], line: usize) {
        for p in parts {
            match p {
                Part::Var { name, index, .. } => {
                    self.read(name, line);
                    if let Some(ix) = index {
                        for i in [&ix.from, &ix.to].into_iter().flatten() {
                            if let Idx::Var(v) = i {
                                self.read(v, line);
                            }
                        }
                    }
                }
                Part::Sub(b, _) => self.block(b, true),
                Part::Dq(inner) => self.parts(inner, line),
                Part::Brace(words) => {
                    for w in words {
                        self.word(w, line);
                    }
                }
                Part::Lit(_) | Part::Quoted(_) => {}
            }
        }
    }

    fn stmt(&mut self, s: &Stmt, line: usize, in_sub: bool) {
        match s {
            Stmt::Simple(words) => {
                let n = words.iter().take_while(|w| env_prefix(w).is_some()).count();
                let rest = &words[n..];
                if let Some(cmd) = rest.first().and_then(|w| w.plain()) {
                    if in_sub {
                        self.info.in_sub.insert(cmd.to_string());
                    }
                    let args = plain_args(&rest[1..]);
                    match cmd {
                        "defined" => {
                            for a in args.iter().filter(|a| !a.starts_with('-')) {
                                self.info.guarded.insert(a.split('[').next().unwrap_or(a).to_string());
                            }
                        }
                        "default" | "read" | "set" => {
                            for a in args.iter().filter(|a| !a.starts_with('-')).take(if cmd == "read" { usize::MAX } else { 1 }) {
                                self.info.set.insert(a.clone());
                            }
                        }
                        "source" => {
                            if let Some(path) = rest.get(1).and_then(|w| literal(w, &self.here)) {
                                self.source(&path, line);
                            }
                        }
                        _ => {}
                    }
                }
                for w in words {
                    self.word(w, line);
                }
            }
            Stmt::Assign { name, values, .. } => {
                self.info.set.insert(name.clone());
                for w in values.iter().flatten() {
                    self.word(w, line);
                }
            }
            Stmt::If { arms, other } => {
                for (c, b) in arms {
                    match self.known_test(c) {
                        Some(false) => continue,
                        Some(true) => {
                            self.block(b, in_sub);
                            return;
                        }
                        None => {
                            self.andor(c, line, in_sub);
                            self.block(b, in_sub);
                        }
                    }
                }
                if let Some(b) = other {
                    self.block(b, in_sub);
                }
            }
            Stmt::While { cond, body } => {
                self.andor(cond, line, in_sub);
                self.block(body, in_sub);
            }
            Stmt::For { var, items, body } => {
                self.info.set.insert(var.clone());
                for w in items {
                    self.word(w, line);
                }
                self.block(body, in_sub);
            }
            Stmt::Match { subject, arms } => {
                if let Some(v) = self.const_of(subject) {
                    for (pats, b) in arms {
                        if pats.iter().any(|p| literal(p, &self.here).is_some_and(|p| crate::glob::matches(&p, &v))) {
                            self.block(b, in_sub);
                            return;
                        }
                    }
                    return;
                }
                self.word(subject, line);
                for (pats, b) in arms {
                    for w in pats {
                        self.word(w, line);
                    }
                    self.block(b, in_sub);
                }
            }
            Stmt::Func { name, body } => {
                self.info.funcs.push((name.clone(), self.file.clone(), body.clone()));
                self.block(body, false);
            }
            Stmt::Group(b) => self.block(b, in_sub),
            Stmt::CdBlock(w, b, _) => {
                self.word(w, line);
                self.block(b, in_sub);
            }
        }
    }

    fn const_of(&self, w: &Word) -> Option<String> {
        let parts = match w.parts.as_slice() {
            [Part::Dq(inner)] => inner.as_slice(),
            p => p,
        };
        match parts {
            [Part::Var { name, index: None, count: false, indirect: false }] => self.consts.get(name).cloned(),
            _ => None,
        }
    }

    fn known_test(&self, a: &AndOr) -> Option<bool> {
        if !a.rest.is_empty() || a.first.elems.len() != 1 {
            return None;
        }
        let Stmt::Simple(words) = &a.first.elems[0].stmt else { return None };
        let w: &[Word] = match words.first().and_then(|w| w.plain()) {
            Some("test") => &words[1..],
            Some("[") if words.last().and_then(|w| w.plain()) == Some("]") => &words[1..words.len() - 1],
            _ => return None,
        };
        let [l, op, r] = w else { return None };
        let (v, lit) = match (self.const_of(l), self.const_of(r)) {
            (Some(v), None) => (v, literal(r, &self.here)?),
            (None, Some(v)) => (v, literal(l, &self.here)?),
            _ => return None,
        };
        let eq = match op.plain()? {
            "=" | "==" => true,
            "!=" => false,
            _ => return None,
        };
        Some(((v == lit) == eq) != a.first.neg)
    }

    fn source(&mut self, path: &str, line: usize) {
        if self.depth >= 8 {
            return;
        }
        let text = match std::fs::read_to_string(path) {
            Ok(t) => t,
            Err(e) => {
                self.problems.push(format!("{}:{line}: cannot read {path}: {e}", self.file));
                return;
            }
        };
        match parse(&text) {
            Ok(b) => {
                let (file, here) = (self.file.clone(), self.here.clone());
                self.file = path.to_string();
                self.here = dir_of(path);
                self.depth += 1;
                self.block(&b, false);
                self.depth -= 1;
                self.file = file;
                self.here = here;
            }
            Err(e) => self.problems.push(format!("{path}: {e}")),
        }
    }
}

fn dir_of(path: &str) -> String {
    match std::path::Path::new(path).parent().map(|p| p.to_string_lossy().to_string()) {
        Some(d) if !d.is_empty() => d,
        _ => ".".to_string(),
    }
}

fn bare_test(l: &Line) -> bool {
    let a = &l.body;
    if !a.rest.is_empty() || a.first.neg || a.first.elems.len() != 1 {
        return false;
    }
    match &a.first.elems[0].stmt {
        Stmt::Simple(words) => matches!(words.first().and_then(|w| w.plain()), Some("test" | "[")),
        _ => false,
    }
}

pub fn check(file: &str, known: &HashSet<String>, consts: &BTreeMap<String, String>) -> Vec<String> {
    let text = match std::fs::read_to_string(file) {
        Ok(t) => t,
        Err(e) => return vec![format!("{file}: {e}")],
    };
    let b = match parse(&text) {
        Ok(b) => b,
        Err(e) => return vec![format!("{file}: {e}")],
    };
    let mut info = Info::default();
    let mut w = Walker { info: &mut info, consts, file: file.to_string(), here: dir_of(file), depth: 0, problems: Vec::new() };
    w.block(&b, false);
    let mut problems = std::mem::take(&mut w.problems);
    let mut all = Info::default();
    let none = BTreeMap::new();
    let mut w = Walker { info: &mut all, consts: &none, file: file.to_string(), here: dir_of(file), depth: 0, problems: Vec::new() };
    w.block(&b, false);
    info.guarded.extend(all.guarded);
    let mut found: Vec<(String, usize, String)> = Vec::new();
    for (name, (f, line)) in &info.reads {
        if info.set.contains(name) || info.guarded.contains(name) || known.contains(name) || SPECIAL.contains(&name.as_str()) {
            continue;
        }
        found.push((f.clone(), *line, format!("${name} is read, but nothing here sets it; give it a value, check it with defined, or use default {name} VALUE")));
    }
    for (name, f, body) in &info.funcs {
        if !info.in_sub.contains(name) {
            continue;
        }
        for l in body.iter().take(body.len().saturating_sub(1)) {
            if bare_test(l) {
                found.push((f.clone(), l.line, format!("a failing test here ends {name}, whose output $(...) takes; write if test ... {{ ... }} instead")));
            }
        }
    }
    found.sort();
    problems.extend(found.into_iter().map(|(f, line, m)| format!("{f}:{line}: {m}")));
    problems
}
