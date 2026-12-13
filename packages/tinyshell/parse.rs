use std::rc::Rc;

#[derive(Debug, Clone)]
pub enum Idx {
    Num(i64),
    Var(String),
}

#[derive(Debug, Clone)]
pub struct Index {
    pub from: Option<Idx>,
    pub to: Option<Idx>,
    pub range: bool,
}

#[derive(Debug, Clone)]
pub enum Part {
    Lit(String),
    Quoted(String),
    Var { name: String, index: Option<Index>, count: bool, indirect: bool },
    Sub(Rc<Block>, String),
    Dq(Vec<Part>),
    Brace(Vec<Word>),
}

#[derive(Debug, Clone, Default)]
pub struct Word {
    pub parts: Vec<Part>,
}

impl Word {
    pub fn plain(&self) -> Option<&str> {
        match self.parts.as_slice() {
            [Part::Lit(s)] => Some(s),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum RKind {
    Out,
    Append,
    In,
    Dup(i32),
    Both,
    BothAppend,
    Here,
}

#[derive(Debug, Clone)]
pub struct Redir {
    pub fd: i32,
    pub kind: RKind,
    pub target: Option<Word>,
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Scope {
    Auto,
    Local,
    Global,
}

#[derive(Debug, Clone)]
pub enum Stmt {
    Simple(Vec<Word>),
    Assign { scope: Scope, export: bool, name: String, append: bool, values: Option<Vec<Word>> },
    If { arms: Vec<(AndOr, Block)>, other: Option<Block> },
    While { cond: AndOr, body: Block },
    For { var: String, items: Vec<Word>, body: Block },
    Match { subject: Word, arms: Vec<(Vec<Word>, Block)> },
    Func { name: String, body: Rc<Block> },
    Group(Block),
    CdBlock(Word, Block, bool),
}

#[derive(Debug, Clone)]
pub struct Elem {
    pub stmt: Stmt,
    pub redirs: Vec<Redir>,
}

#[derive(Debug, Clone)]
pub struct Pipeline {
    pub neg: bool,
    pub elems: Vec<Elem>,
}

#[derive(Debug, Clone)]
pub struct AndOr {
    pub first: Pipeline,
    pub rest: Vec<(bool, Pipeline)>,
}

#[derive(Debug, Clone)]
pub struct Line {
    pub line: usize,
    pub text: String,
    pub body: AndOr,
}

pub type Block = Vec<Line>;

pub struct Parser {
    s: Vec<char>,
    i: usize,
    line: usize,
    depth: usize,
    cond: bool,
}

pub type PResult<T> = Result<T, String>;

fn is_name_start(c: char) -> bool {
    c.is_ascii_alphabetic() || c == '_'
}

fn is_name_char(c: char) -> bool {
    c.is_ascii_alphanumeric() || c == '_'
}

pub fn is_func_name(s: &str) -> bool {
    !s.is_empty()
        && s.chars().next().is_some_and(|c| c.is_ascii_alphabetic() || c == '_')
        && s.chars().all(|c| c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.' | ':' | '+' | '@'))
}

pub fn env_prefix(w: &Word) -> Option<String> {
    match w.parts.first() {
        Some(Part::Lit(s)) => {
            let (name, _) = s.split_once('=')?;
            if is_var_name(name) { Some(name.to_string()) } else { None }
        }
        _ => None,
    }
}

fn quoted_wildcard(src: &[char]) -> bool {
    let mut quote = None;
    let mut k = 0;
    while k < src.len() {
        let c = src[k];
        match (quote, c) {
            (None, '\\') => k += 1,
            (None, '\'' | '"') => quote = Some(c),
            (Some('"'), '\\') => k += 1,
            (Some(q), _) if c == q => quote = None,
            (Some(_), '*' | '?') => return true,
            _ => {}
        }
        k += 1;
    }
    false
}

pub fn is_var_name(s: &str) -> bool {
    s.chars().next().is_some_and(is_name_start) && s.chars().all(is_name_char)
}

const KEYWORDS: &[&str] = &["if", "else", "while", "for", "match", "local", "global", "export"];

impl Parser {
    pub fn new(text: &str) -> Parser {
        Parser { s: text.chars().collect(), i: 0, line: 1, depth: 0, cond: false }
    }

    fn peek(&self) -> Option<char> {
        self.s.get(self.i).copied()
    }

    fn peek_at(&self, n: usize) -> Option<char> {
        self.s.get(self.i + n).copied()
    }

    fn bump(&mut self) -> Option<char> {
        let c = self.s.get(self.i).copied();
        if let Some(c) = c {
            self.i += 1;
            if c == '\n' {
                self.line += 1;
            }
        }
        c
    }

    fn err<T>(&self, msg: &str) -> PResult<T> {
        Err(format!("line {}: {}", self.line, msg))
    }

    fn skip_ws(&mut self) {
        loop {
            match self.peek() {
                Some(' ') | Some('\t') => {
                    self.bump();
                }
                Some('\\') if self.peek_at(1) == Some('\n') => {
                    self.bump();
                    self.bump();
                }
                _ => break,
            }
        }
    }

    fn skip_comment(&mut self) {
        if self.peek() == Some('#') {
            while let Some(c) = self.peek() {
                if c == '\n' {
                    break;
                }
                self.bump();
            }
        }
    }

    fn skip_blank(&mut self) {
        loop {
            self.skip_ws();
            self.skip_comment();
            match self.peek() {
                Some('\n') | Some(';') => {
                    self.bump();
                }
                _ => break,
            }
        }
    }

    fn skip_ws_nl(&mut self) {
        loop {
            self.skip_ws();
            self.skip_comment();
            if self.peek() == Some('\n') {
                self.bump();
            } else {
                break;
            }
        }
    }

    fn boundary(&self, n: usize) -> bool {
        match self.peek_at(n) {
            None => true,
            Some(c) => c == ' ' || c == '\t' || c == '\n' || c == ';' || (c == ')' && self.depth > 0),
        }
    }

    fn at_open_brace(&self) -> bool {
        self.peek() == Some('{') && (self.boundary(1) || self.peek_at(1) == Some('#'))
    }

    fn at_close_brace(&self) -> bool {
        self.peek() == Some('}') && (self.boundary(1) || matches!(self.peek_at(1), Some('>') | Some('<') | Some('|') | Some('&') | Some('2') | Some('#')))
    }

    fn at_end(&self) -> bool {
        match self.peek() {
            None => true,
            Some('\n') | Some(';') | Some('#') => true,
            Some(')') => self.depth > 0,
            Some('|') => true,
            Some('&') => self.peek_at(1) == Some('&'),
            _ => self.at_close_brace(),
        }
    }

    pub fn parse_program(&mut self) -> PResult<Block> {
        let b = self.parse_block(false)?;
        if self.i < self.s.len() {
            return self.err(&format!("unexpected '{}'", self.s[self.i]));
        }
        Ok(b)
    }

    fn parse_block(&mut self, brace: bool) -> PResult<Block> {
        let old = std::mem::replace(&mut self.cond, false);
        let r = self.parse_block_inner(brace);
        self.cond = old;
        r
    }

    fn parse_block_inner(&mut self, brace: bool) -> PResult<Block> {
        let mut out = Vec::new();
        loop {
            self.skip_blank();
            match self.peek() {
                None => {
                    if brace {
                        return self.err("missing '}'");
                    }
                    return Ok(out);
                }
                Some('}') if brace && self.at_close_brace() => {
                    self.bump();
                    return Ok(out);
                }
                Some(')') if self.depth > 0 => return Ok(out),
                _ => {}
            }
            let line = self.line;
            let start = self.i;
            let body = self.parse_andor()?;
            let text: String = self.s[start..self.i].iter().collect::<String>().trim().to_string();
            out.push(Line { line, text, body });
            self.skip_ws();
            self.skip_comment();
            match self.peek() {
                None | Some('\n') | Some(';') => {}
                Some('}') if brace => {}
                Some(')') if self.depth > 0 => {}
                Some(c) => return self.err(&format!("unexpected '{c}'")),
            }
        }
    }

    fn parse_andor(&mut self) -> PResult<AndOr> {
        let first = self.parse_pipeline()?;
        let mut rest = Vec::new();
        loop {
            self.skip_ws();
            let and = match (self.peek(), self.peek_at(1)) {
                (Some('&'), Some('&')) => true,
                (Some('|'), Some('|')) => false,
                _ => break,
            };
            self.bump();
            self.bump();
            self.skip_ws_nl();
            rest.push((and, self.parse_pipeline()?));
        }
        Ok(AndOr { first, rest })
    }

    fn parse_pipeline(&mut self) -> PResult<Pipeline> {
        self.skip_ws();
        let mut neg = false;
        if self.peek() == Some('!') && self.boundary(1) {
            self.bump();
            neg = true;
        }
        let mut elems = vec![self.parse_elem()?];
        loop {
            self.skip_ws();
            if self.peek() == Some('|') && self.peek_at(1) != Some('|') {
                self.bump();
                self.skip_ws_nl();
                elems.push(self.parse_elem()?);
            } else {
                break;
            }
        }
        Ok(Pipeline { neg, elems })
    }

    fn peek_plain_word(&self) -> Option<String> {
        let mut j = self.i;
        let mut w = String::new();
        while let Some(&c) = self.s.get(j) {
            if c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.' | ':' | '+' | '=' | '@') {
                w.push(c);
                j += 1;
            } else {
                break;
            }
        }
        match self.s.get(j) {
            None | Some(' ') | Some('\t') | Some('\n') | Some(';') => Some(w),
            Some(')') if self.depth > 0 => Some(w),
            _ => None,
        }
    }

    fn take_plain(&mut self, w: &str) {
        for _ in 0..w.chars().count() {
            self.bump();
        }
    }

    fn parse_cond(&mut self) -> PResult<AndOr> {
        let old = std::mem::replace(&mut self.cond, true);
        let r = self.parse_andor();
        self.cond = old;
        r
    }

    fn expect_open(&mut self, what: &str) -> PResult<()> {
        self.skip_ws();
        if !self.at_open_brace() {
            return self.err(&format!("expected '{{' after {what}"));
        }
        self.bump();
        Ok(())
    }

    fn parse_elem(&mut self) -> PResult<Elem> {
        self.skip_ws();
        let stmt = self.parse_stmt()?;
        let mut redirs = Vec::new();
        loop {
            self.skip_ws();
            match self.try_redir()? {
                Some(r) => redirs.push(r),
                None => break,
            }
        }
        Ok(Elem { stmt, redirs })
    }

    fn parse_stmt(&mut self) -> PResult<Stmt> {
        if self.at_open_brace() {
            self.bump();
            return Ok(Stmt::Group(self.parse_block(true)?));
        }
        let first = self.peek_plain_word();
        match first.as_deref() {
            Some("if") => {
                self.take_plain("if");
                let mut arms = Vec::new();
                let mut other = None;
                loop {
                    let cond = self.parse_cond()?;
                    self.expect_open("the if condition")?;
                    let body = self.parse_block(true)?;
                    arms.push((cond, body));
                    let save = (self.i, self.line);
                    self.skip_ws();
                    if self.peek_plain_word().as_deref() == Some("else") {
                        self.take_plain("else");
                        self.skip_ws();
                        if self.peek_plain_word().as_deref() == Some("if") {
                            self.take_plain("if");
                            continue;
                        }
                        self.expect_open("else")?;
                        other = Some(self.parse_block(true)?);
                    } else {
                        (self.i, self.line) = save;
                    }
                    break;
                }
                return Ok(Stmt::If { arms, other });
            }
            Some("while") => {
                self.take_plain("while");
                let cond = self.parse_cond()?;
                self.expect_open("the while condition")?;
                let body = self.parse_block(true)?;
                return Ok(Stmt::While { cond, body });
            }
            Some("for") => {
                self.take_plain("for");
                self.skip_ws();
                let var = self.peek_plain_word().unwrap_or_default();
                if !is_var_name(&var) {
                    return self.err("expected a variable name after for");
                }
                self.take_plain(&var);
                self.skip_ws();
                if self.peek_plain_word().as_deref() != Some("in") {
                    return self.err("expected 'in' in for");
                }
                self.take_plain("in");
                let mut items = Vec::new();
                loop {
                    self.skip_ws();
                    if self.at_open_brace() {
                        break;
                    }
                    if self.at_end() {
                        return self.err("expected '{' after the for list");
                    }
                    items.push(self.parse_word()?);
                }
                self.bump();
                let body = self.parse_block(true)?;
                return Ok(Stmt::For { var, items, body });
            }
            Some("match") => {
                self.take_plain("match");
                self.skip_ws();
                let subject = self.parse_word()?;
                self.expect_open("match")?;
                let mut arms = Vec::new();
                loop {
                    self.skip_blank();
                    if self.at_close_brace() {
                        self.bump();
                        break;
                    }
                    if self.peek().is_none() {
                        return self.err("missing '}' after match");
                    }
                    let mut pats = Vec::new();
                    loop {
                        self.skip_ws();
                        if self.at_open_brace() {
                            break;
                        }
                        if self.at_end() {
                            return self.err("expected '{' after the match patterns");
                        }
                        let start = self.i;
                        let w = self.parse_word()?;
                        if quoted_wildcard(&self.s[start..self.i]) {
                            return self.err("a quoted * or ? in a match pattern matches only itself; leave out the quotes (escape spaces with \\), or write \\* and \\? for the characters themselves");
                        }
                        pats.push(w);
                    }
                    self.bump();
                    arms.push((pats, self.parse_block(true)?));
                }
                return Ok(Stmt::Match { subject, arms });
            }
            Some("else") => return self.err("'else' without 'if'"),
            Some(w @ ("local" | "global" | "export")) => {
                let mut scope = Scope::Auto;
                let mut export = false;
                let mut w = w.to_string();
                loop {
                    match w.as_str() {
                        "local" if scope == Scope::Auto => scope = Scope::Local,
                        "global" if scope == Scope::Auto => scope = Scope::Global,
                        "export" if !export => export = true,
                        _ => break,
                    }
                    self.take_plain(&w);
                    self.skip_ws();
                    w = self.peek_plain_word().unwrap_or_default();
                }
                if !is_var_name(&w) {
                    return self.err("expected a variable name");
                }
                if w == "args" && (scope != Scope::Auto || export) {
                    return self.err("args holds the arguments of the function; give this variable another name");
                }
                self.take_plain(&w);
                self.skip_ws();
                let op = self.peek_plain_word();
                if matches!(op.as_deref(), Some("=") | Some("+=")) {
                    return self.parse_assign(scope, export, w);
                }
                if !self.at_end() {
                    return self.err(&format!("expected '=' after {w}"));
                }
                if !export {
                    return self.err(&format!("expected '=' after {w}"));
                }
                return Ok(Stmt::Assign { scope, export, name: w, append: false, values: None });
            }
            Some(w) if !w.is_empty() && !KEYWORDS.contains(&w) => {
                let save = (self.i, self.line);
                let w = w.to_string();
                self.take_plain(&w);
                self.skip_ws();
                let op = self.peek_plain_word();
                if is_var_name(&w) && matches!(op.as_deref(), Some("=") | Some("+=")) {
                    return self.parse_assign(Scope::Auto, false, w);
                }
                if w == "cd" || w == "in" {
                    (self.i, self.line) = save;
                } else if self.at_open_brace() && is_func_name(&w) && !self.cond {
                    self.bump();
                    let body = self.parse_block(true)?;
                    return Ok(Stmt::Func { name: w, body: Rc::new(body) });
                } else {
                    (self.i, self.line) = save;
                }
            }
            _ => {}
        }
        let mut words: Vec<Word> = Vec::new();
        loop {
            self.skip_ws();
            if self.at_end() {
                break;
            }
            if self.at_redir() {
                break;
            }
            if self.at_open_brace() && words.len() == 2 && matches!(words[0].plain(), Some("cd") | Some("in")) {
                let create = words[0].plain() == Some("in");
                self.bump();
                let body = self.parse_block(true)?;
                return Ok(Stmt::CdBlock(words.pop().unwrap(), body, create));
            }
            if self.at_open_brace() {
                break;
            }
            words.push(self.parse_word()?);
        }
        if !words.is_empty() && words.iter().all(|w| env_prefix(w).is_some()) {
            let name = env_prefix(&words[0]).unwrap_or_default();
            return self.err(&format!("write '{name} = ...' with spaces around '=' to assign, or put a command after {name}=..."));
        }
        if words.is_empty() && !self.at_redir() {
            return self.err("expected a command");
        }
        Ok(Stmt::Simple(words))
    }

    fn parse_assign(&mut self, scope: Scope, export: bool, name: String) -> PResult<Stmt> {
        let op = self.peek_plain_word().unwrap_or_default();
        self.take_plain(&op);
        let append = op == "+=";
        let mut values = Vec::new();
        self.skip_ws();
        if self.peek() == Some('(') && (self.boundary(1) || matches!(self.peek_at(1), Some('#') | Some(')'))) {
            self.bump();
            loop {
                self.skip_ws_nl();
                if self.peek() == Some(')') {
                    self.bump();
                    break;
                }
                if self.peek().is_none() {
                    return self.err("missing ')' in the list");
                }
                let save = self.depth;
                self.depth = 1;
                let w = self.parse_word();
                self.depth = save;
                values.push(w?);
            }
        } else {
            loop {
                self.skip_ws();
                if self.at_end() || self.at_redir() || (self.cond && self.at_open_brace()) {
                    break;
                }
                values.push(self.parse_word()?);
            }
        }
        Ok(Stmt::Assign { scope, export, name, append, values: Some(values) })
    }

    fn at_redir(&self) -> bool {
        match (self.peek(), self.peek_at(1)) {
            (Some('>'), _) | (Some('<'), _) => true,
            (Some('&'), Some('>')) => true,
            (Some(c), Some('>')) if c.is_ascii_digit() => true,
            _ => false,
        }
    }

    fn try_redir(&mut self) -> PResult<Option<Redir>> {
        if !self.at_redir() {
            return Ok(None);
        }
        let mut fd = 1;
        let mut both = false;
        match self.peek() {
            Some('&') => {
                self.bump();
                both = true;
            }
            Some(c) if c.is_ascii_digit() => {
                fd = c.to_digit(10).unwrap() as i32;
                self.bump();
            }
            Some('<') => {
                self.bump();
                let kind = if self.peek() == Some('<') && self.peek_at(1) == Some('<') {
                    self.bump();
                    self.bump();
                    RKind::Here
                } else {
                    RKind::In
                };
                self.skip_ws();
                return Ok(Some(Redir { fd: 0, kind, target: Some(self.parse_word()?) }));
            }
            _ => {}
        }
        self.bump();
        let append = if self.peek() == Some('>') {
            self.bump();
            true
        } else {
            false
        };
        if !both && self.peek() == Some('&') {
            self.bump();
            match self.peek() {
                Some(c) if c.is_ascii_digit() => {
                    self.bump();
                    return Ok(Some(Redir { fd, kind: RKind::Dup(c.to_digit(10).unwrap() as i32), target: None }));
                }
                _ => return self.err("expected a file descriptor after '>&'"),
            }
        }
        self.skip_ws();
        if self.at_end() {
            return self.err("expected a file name after the redirection");
        }
        let target = Some(self.parse_word()?);
        let kind = match (both, append) {
            (true, false) => RKind::Both,
            (true, true) => RKind::BothAppend,
            (false, true) => RKind::Append,
            (false, false) => RKind::Out,
        };
        Ok(Some(Redir { fd, kind, target }))
    }

    fn word_end(&self) -> bool {
        match self.peek() {
            None => true,
            Some(c) => matches!(c, ' ' | '\t' | '\n' | ';' | '|') || (c == ')' && self.depth > 0) || (c == '&' && matches!(self.peek_at(1), Some('&') | Some('>'))),
        }
    }

    pub fn parse_word(&mut self) -> PResult<Word> {
        let mut parts = Vec::new();
        self.word_parts(&mut parts, false)?;
        if parts.is_empty() {
            return self.err("expected a word");
        }
        Ok(Word { parts })
    }

    fn push_lit(parts: &mut Vec<Part>, c: char, quoted: bool) {
        match (parts.last_mut(), quoted) {
            (Some(Part::Lit(s)), false) => s.push(c),
            (Some(Part::Quoted(s)), true) => s.push(c),
            _ => parts.push(if quoted { Part::Quoted(c.to_string()) } else { Part::Lit(c.to_string()) }),
        }
    }

    fn word_parts(&mut self, parts: &mut Vec<Part>, in_brace: bool) -> PResult<()> {
        loop {
            if self.word_end() {
                return Ok(());
            }
            let c = self.peek().unwrap();
            if in_brace && (c == ',' || c == '}') {
                return Ok(());
            }
            match c {
                '\'' => {
                    self.bump();
                    let mut s = String::new();
                    loop {
                        match self.bump() {
                            None => return self.err("missing closing '"),
                            Some('\'') => break,
                            Some(c) => s.push(c),
                        }
                    }
                    match parts.last_mut() {
                        Some(Part::Quoted(q)) => q.push_str(&s),
                        _ => parts.push(Part::Quoted(s)),
                    }
                }
                '"' => {
                    self.bump();
                    let inner = self.dq_parts()?;
                    parts.push(Part::Dq(inner));
                }
                '\\' => {
                    self.bump();
                    match self.bump() {
                        None => Self::push_lit(parts, '\\', true),
                        Some('\n') => {}
                        Some('n') => Self::push_lit(parts, '\n', true),
                        Some('t') => Self::push_lit(parts, '\t', true),
                        Some('r') => Self::push_lit(parts, '\r', true),
                        Some('e') => Self::push_lit(parts, '\x1b', true),
                        Some(c) => Self::push_lit(parts, c, true),
                    }
                }
                '$' => {
                    if !self.dollar(parts)? {
                        self.bump();
                        Self::push_lit(parts, '$', true);
                    }
                }
                '{' => {
                    if let Some(alts) = self.try_brace()? {
                        parts.push(Part::Brace(alts));
                    } else {
                        self.bump();
                        Self::push_lit(parts, '{', false);
                    }
                }
                _ => {
                    self.bump();
                    Self::push_lit(parts, c, false);
                }
            }
        }
    }

    fn try_brace(&mut self) -> PResult<Option<Vec<Word>>> {
        let mut j = self.i + 1;
        let mut depth = 0;
        let mut comma = false;
        loop {
            match self.s.get(j) {
                None | Some(' ') | Some('\t') | Some('\n') | Some(';') => return Ok(None),
                Some('\\') => j += 1,
                Some('\'') => {
                    j += 1;
                    while self.s.get(j).is_some_and(|&c| c != '\'') {
                        j += 1;
                    }
                }
                Some('"') => {
                    j += 1;
                    while self.s.get(j).is_some_and(|&c| c != '"') {
                        if self.s[j] == '\\' {
                            j += 1;
                        }
                        j += 1;
                    }
                }
                Some('{') => depth += 1,
                Some('}') => {
                    if depth == 0 {
                        break;
                    }
                    depth -= 1;
                }
                Some(',') if depth == 0 => comma = true,
                _ => {}
            }
            j += 1;
        }
        if !comma {
            return Ok(None);
        }
        self.bump();
        let mut alts = Vec::new();
        loop {
            let mut p = Vec::new();
            self.word_parts(&mut p, true)?;
            alts.push(Word { parts: p });
            match self.bump() {
                Some(',') => continue,
                Some('}') => break,
                _ => return self.err("missing '}' in brace expansion"),
            }
        }
        Ok(Some(alts))
    }

    fn dq_parts(&mut self) -> PResult<Vec<Part>> {
        let mut parts = Vec::new();
        loop {
            match self.peek() {
                None => return self.err("missing closing \""),
                Some('"') => {
                    self.bump();
                    return Ok(parts);
                }
                Some('\\') => {
                    self.bump();
                    match self.bump() {
                        Some(c @ ('"' | '\\' | '$')) => Self::push_lit(&mut parts, c, true),
                        Some('\n') => {}
                        Some(c) => {
                            Self::push_lit(&mut parts, '\\', true);
                            Self::push_lit(&mut parts, c, true);
                        }
                        None => return self.err("missing closing \""),
                    }
                }
                Some('$') => {
                    if !self.dollar(&mut parts)? {
                        self.bump();
                        Self::push_lit(&mut parts, '$', true);
                    }
                }
                Some(c) => {
                    self.bump();
                    Self::push_lit(&mut parts, c, true);
                }
            }
        }
    }

    fn dollar(&mut self, parts: &mut Vec<Part>) -> PResult<bool> {
        let next = self.peek_at(1);
        if next == Some('(') {
            let start = self.i;
            self.bump();
            self.bump();
            self.depth += 1;
            let body = self.parse_block(false);
            self.depth -= 1;
            let body = body?;
            if self.peek() != Some(')') {
                return self.err("missing ')' after $(");
            }
            self.bump();
            let text: String = self.s[start..self.i].iter().collect();
            parts.push(Part::Sub(Rc::new(body), text));
            return Ok(true);
        }
        let mut j = self.i + 1;
        let count = next == Some('#');
        if count {
            j += 1;
        }
        let indirect = self.s.get(j) == Some(&'$');
        if indirect {
            j += 1;
        }
        let braced = !indirect && self.s.get(j) == Some(&'{');
        if braced {
            j += 1;
        }
        if !self.s.get(j).is_some_and(|&c| is_name_start(c)) {
            return Ok(false);
        }
        let mut name = String::new();
        while let Some(&c) = self.s.get(j) {
            if is_name_char(c) {
                name.push(c);
                j += 1;
            } else {
                break;
            }
        }
        if braced {
            if self.s.get(j) != Some(&'}') {
                return Ok(false);
            }
            j += 1;
        }
        while self.i < j {
            self.bump();
        }
        let mut index = None;
        if !count && self.peek() == Some('[') {
            index = self.try_index();
        }
        parts.push(Part::Var { name, index, count, indirect });
        Ok(true)
    }

    fn read_idx(&self, j: &mut usize) -> Option<Idx> {
        let mut k = *j;
        if self.s.get(k) == Some(&'$') {
            k += 1;
            let mut name = String::new();
            while let Some(&c) = self.s.get(k) {
                if is_name_char(c) {
                    name.push(c);
                    k += 1;
                } else {
                    break;
                }
            }
            if !is_var_name(&name) {
                return None;
            }
            *j = k;
            return Some(Idx::Var(name));
        }
        let mut num = String::new();
        if self.s.get(k) == Some(&'-') {
            num.push('-');
            k += 1;
        }
        while let Some(&c) = self.s.get(k) {
            if c.is_ascii_digit() {
                num.push(c);
                k += 1;
            } else {
                break;
            }
        }
        let n = num.parse().ok()?;
        *j = k;
        Some(Idx::Num(n))
    }

    fn try_index(&mut self) -> Option<Index> {
        let mut j = self.i + 1;
        let from = self.read_idx(&mut j);
        let mut range = false;
        let mut to = None;
        if self.s.get(j) == Some(&'.') && self.s.get(j + 1) == Some(&'.') {
            range = true;
            j += 2;
            to = self.read_idx(&mut j);
        }
        if self.s.get(j) != Some(&']') || (from.is_none() && !range) {
            return None;
        }
        j += 1;
        while self.i < j {
            self.bump();
        }
        Some(Index { from, to, range })
    }
}

pub fn parse(text: &str) -> PResult<Block> {
    let text = text.strip_prefix("#!").map(|t| t.find('\n').map(|n| &t[n..]).unwrap_or("")).unwrap_or(text);
    Parser::new(text).parse_program()
}
