#[derive(Debug, Clone)]
enum Item {
    Ch(char),
    Range(char, char),
    Class(String),
    Digit(bool),
    Word(bool),
    Space(bool),
}

#[derive(Debug, Clone)]
enum Node {
    Char(char),
    Any,
    Set(Vec<Item>, bool),
    Start,
    End,
    WordB(bool),
    Group(Box<Node>, Option<usize>),
    Alt(Vec<Node>),
    Cat(Vec<Node>),
    Rep(Box<Node>, usize, usize, bool),
    Back(usize),
}

pub struct Regex {
    node: Node,
    pub groups: usize,
    icase: bool,
}

struct P<'a> {
    s: &'a [char],
    i: usize,
    groups: usize,
}

impl P<'_> {
    fn alt(&mut self) -> Result<Node, String> {
        let mut alts = vec![self.cat()?];
        while self.s.get(self.i) == Some(&'|') {
            self.i += 1;
            alts.push(self.cat()?);
        }
        Ok(if alts.len() == 1 { alts.pop().unwrap() } else { Node::Alt(alts) })
    }

    fn cat(&mut self) -> Result<Node, String> {
        let mut items = Vec::new();
        while let Some(&c) = self.s.get(self.i) {
            if c == '|' || c == ')' {
                break;
            }
            let atom = self.atom()?;
            let atom = self.quant(atom)?;
            items.push(atom);
        }
        Ok(Node::Cat(items))
    }

    fn num(&mut self) -> Option<usize> {
        let start = self.i;
        while self.s.get(self.i).is_some_and(|c| c.is_ascii_digit()) {
            self.i += 1;
        }
        if start == self.i {
            return None;
        }
        self.s[start..self.i].iter().collect::<String>().parse().ok()
    }

    fn quant(&mut self, atom: Node) -> Result<Node, String> {
        let (min, max) = match self.s.get(self.i) {
            Some('*') => (0, usize::MAX),
            Some('+') => (1, usize::MAX),
            Some('?') => (0, 1),
            Some('{') => {
                let save = self.i;
                self.i += 1;
                let Some(lo) = self.num() else {
                    self.i = save;
                    return Ok(atom);
                };
                let hi = if self.s.get(self.i) == Some(&',') {
                    self.i += 1;
                    self.num().unwrap_or(usize::MAX)
                } else {
                    lo
                };
                if self.s.get(self.i) != Some(&'}') {
                    self.i = save;
                    return Ok(atom);
                }
                (lo, hi)
            }
            _ => return Ok(atom),
        };
        self.i += 1;
        let mut greedy = true;
        if self.s.get(self.i) == Some(&'?') {
            greedy = false;
            self.i += 1;
        } else if self.s.get(self.i) == Some(&'+') {
            self.i += 1;
        }
        Ok(Node::Rep(Box::new(atom), min, max, greedy))
    }

    fn escape_item(&mut self, c: char) -> Item {
        match c {
            'd' => Item::Digit(true),
            'D' => Item::Digit(false),
            'w' => Item::Word(true),
            'W' => Item::Word(false),
            's' => Item::Space(true),
            'S' => Item::Space(false),
            'n' => Item::Ch('\n'),
            't' => Item::Ch('\t'),
            'r' => Item::Ch('\r'),
            c => Item::Ch(c),
        }
    }

    fn atom(&mut self) -> Result<Node, String> {
        let c = self.s[self.i];
        self.i += 1;
        Ok(match c {
            '.' => Node::Any,
            '^' => Node::Start,
            '$' => Node::End,
            '(' => {
                let mut cap = true;
                if self.s.get(self.i) == Some(&'?') && self.s.get(self.i + 1) == Some(&':') {
                    self.i += 2;
                    cap = false;
                }
                let n = if cap {
                    self.groups += 1;
                    Some(self.groups)
                } else {
                    None
                };
                let inner = self.alt()?;
                if self.s.get(self.i) != Some(&')') {
                    return Err("missing ) in regex".into());
                }
                self.i += 1;
                Node::Group(Box::new(inner), n)
            }
            '[' => self.set()?,
            '\\' => {
                let Some(&e) = self.s.get(self.i) else { return Err("trailing \\ in regex".into()) };
                self.i += 1;
                match e {
                    'b' => Node::WordB(true),
                    'B' => Node::WordB(false),
                    'A' => Node::Start,
                    'z' | 'Z' => Node::End,
                    '1'..='9' => Node::Back(e.to_digit(10).unwrap() as usize),
                    _ => match self.escape_item(e) {
                        Item::Ch(c) => Node::Char(c),
                        item => Node::Set(vec![item], false),
                    },
                }
            }
            c => Node::Char(c),
        })
    }

    fn set(&mut self) -> Result<Node, String> {
        let mut neg = false;
        if self.s.get(self.i) == Some(&'^') {
            neg = true;
            self.i += 1;
        }
        let mut items = Vec::new();
        let mut first = true;
        loop {
            let Some(&c) = self.s.get(self.i) else { return Err("missing ] in regex".into()) };
            if c == ']' && !first {
                self.i += 1;
                break;
            }
            first = false;
            self.i += 1;
            let lo = if c == '[' && self.s.get(self.i) == Some(&':') {
                let rest: String = self.s[self.i + 1..].iter().collect();
                if let Some(end) = rest.find(":]") {
                    let name = rest[..end].to_string();
                    self.i += 1 + end + 2;
                    items.push(Item::Class(name));
                    continue;
                }
                Item::Ch('[')
            } else if c == '\\' {
                let e = self.s.get(self.i).copied().unwrap_or('\\');
                self.i += 1;
                self.escape_item(e)
            } else {
                Item::Ch(c)
            };
            if let Item::Ch(l) = lo {
                if self.s.get(self.i) == Some(&'-') && self.s.get(self.i + 1).is_some_and(|&c| c != ']') {
                    let mut h = self.s[self.i + 1];
                    self.i += 2;
                    if h == '\\' {
                        h = self.s.get(self.i).copied().unwrap_or('\\');
                        self.i += 1;
                    }
                    items.push(Item::Range(l, h));
                    continue;
                }
            }
            items.push(lo);
        }
        Ok(Node::Set(items, neg))
    }
}

fn is_word(c: char) -> bool {
    c.is_alphanumeric() || c == '_'
}

impl Item {
    fn matches(&self, c: char, icase: bool) -> bool {
        match self {
            Item::Ch(x) => *x == c || (icase && x.to_lowercase().eq(c.to_lowercase())),
            Item::Range(a, b) => (*a <= c && c <= *b) || (icase && {
                let l = c.to_ascii_lowercase();
                let u = c.to_ascii_uppercase();
                (*a <= l && l <= *b) || (*a <= u && u <= *b)
            }),
            Item::Class(n) => crate::glob::posix_class(n, c),
            Item::Digit(p) => c.is_ascii_digit() == *p,
            Item::Word(p) => is_word(c) == *p,
            Item::Space(p) => c.is_whitespace() == *p,
        }
    }
}

type Caps = Vec<Option<(usize, usize)>>;

struct M<'a> {
    t: &'a [char],
    icase: bool,
    steps: usize,
}

impl M<'_> {
    fn eq(&self, a: char, b: char) -> bool {
        a == b || (self.icase && a.to_lowercase().eq(b.to_lowercase()))
    }

    fn m(&mut self, n: &Node, i: usize, caps: &mut Caps, k: &mut dyn FnMut(&mut Self, usize, &mut Caps) -> bool) -> bool {
        self.steps += 1;
        if self.steps > 20_000_000 {
            return false;
        }
        match n {
            Node::Char(c) => i < self.t.len() && self.eq(self.t[i], *c) && k(self, i + 1, caps),
            Node::Any => i < self.t.len() && self.t[i] != '\n' && k(self, i + 1, caps),
            Node::Set(items, neg) => i < self.t.len() && items.iter().any(|it| it.matches(self.t[i], self.icase)) != *neg && k(self, i + 1, caps),
            Node::Start => i == 0 && k(self, i, caps),
            Node::End => i == self.t.len() && k(self, i, caps),
            Node::WordB(want) => {
                let a = i > 0 && is_word(self.t[i - 1]);
                let b = i < self.t.len() && is_word(self.t[i]);
                ((a != b) == *want) && k(self, i, caps)
            }
            Node::Back(g) => {
                let Some(Some((s, e))) = caps.get(*g).copied() else { return k(self, i, caps) };
                let len = e - s;
                if i + len > self.t.len() {
                    return false;
                }
                for x in 0..len {
                    if !self.eq(self.t[s + x], self.t[i + x]) {
                        return false;
                    }
                }
                k(self, i + len, caps)
            }
            Node::Group(inner, g) => match g {
                None => self.m(inner, i, caps, k),
                Some(g) => {
                    let g = *g;
                    let old = caps[g];
                    let ok = self.m(inner, i, caps, &mut |me: &mut Self, j, caps: &mut Caps| {
                        let prev = caps[g];
                        caps[g] = Some((i, j));
                        if k(me, j, caps) {
                            return true;
                        }
                        caps[g] = prev;
                        false
                    });
                    if !ok {
                        caps[g] = old;
                    }
                    ok
                }
            },
            Node::Alt(alts) => alts.iter().any(|a| self.m(a, i, caps, k)),
            Node::Cat(items) => self.cat(items, 0, i, caps, k),
            Node::Rep(inner, min, max, greedy) => self.rep(inner, *min, *max, *greedy, 0, i, usize::MAX, caps, k),
        }
    }

    fn cat(&mut self, items: &[Node], n: usize, i: usize, caps: &mut Caps, k: &mut dyn FnMut(&mut Self, usize, &mut Caps) -> bool) -> bool {
        if n == items.len() {
            return k(self, i, caps);
        }
        self.m(&items[n], i, caps, &mut |me: &mut Self, j, caps: &mut Caps| me.cat(items, n + 1, j, caps, k))
    }

    #[allow(clippy::too_many_arguments)]
    fn rep(&mut self, inner: &Node, min: usize, max: usize, greedy: bool, count: usize, i: usize, last: usize, caps: &mut Caps, k: &mut dyn FnMut(&mut Self, usize, &mut Caps) -> bool) -> bool {
        if count >= min && !greedy && k(self, i, caps) {
            return true;
        }
        if count < max && (count < min || i != last) {
            let more = self.m(inner, i, caps, &mut |me: &mut Self, j, caps: &mut Caps| {
                if j == i && count >= min {
                    return false;
                }
                me.rep(inner, min, max, greedy, count + 1, j, i, caps, k)
            });
            if more {
                return true;
            }
        }
        count >= min && greedy && k(self, i, caps)
    }
}

impl Regex {
    pub fn new(pat: &str, icase: bool) -> Result<Regex, String> {
        let s: Vec<char> = pat.chars().collect();
        let mut p = P { s: &s, i: 0, groups: 0 };
        let node = p.alt()?;
        if p.i < s.len() {
            return Err(format!("unmatched ) in regex {pat}"));
        }
        Ok(Regex { node, groups: p.groups, icase })
    }

    pub fn find_at(&self, t: &[char], start: usize) -> Option<Caps> {
        for i in start..=t.len() {
            if let Some(c) = self.match_here(t, i) {
                return Some(c);
            }
            if matches!(&self.node, Node::Cat(v) if matches!(v.first(), Some(Node::Start))) {
                return None;
            }
        }
        None
    }

    fn match_here(&self, t: &[char], i: usize) -> Option<Caps> {
        let mut caps: Caps = vec![None; self.groups + 1];
        let mut m = M { t, icase: self.icase, steps: 0 };
        let mut end = None;
        let ok = m.m(&self.node, i, &mut caps, &mut |_, j, _| {
            end = Some(j);
            true
        });
        if ok {
            caps[0] = Some((i, end.unwrap()));
            Some(caps)
        } else {
            None
        }
    }
}

pub fn expand_replacement(rep: &str, t: &[char], caps: &Caps) -> String {
    let r: Vec<char> = rep.chars().collect();
    let mut out = String::new();
    let mut i = 0;
    let group = |n: usize, out: &mut String| {
        if let Some(Some((s, e))) = caps.get(n) {
            out.extend(&t[*s..*e]);
        }
    };
    while i < r.len() {
        let c = r[i];
        if (c == '$' || c == '\\') && i + 1 < r.len() {
            let d = r[i + 1];
            if d.is_ascii_digit() {
                let mut j = i + 1;
                let mut n = 0;
                while j < r.len() && r[j].is_ascii_digit() && j < i + 3 {
                    n = n * 10 + r[j].to_digit(10).unwrap() as usize;
                    j += 1;
                }
                group(n, &mut out);
                i = j;
                continue;
            }
            if c == '$' && d == '{' {
                if let Some(end) = r[i + 2..].iter().position(|&x| x == '}') {
                    let n: String = r[i + 2..i + 2 + end].iter().collect();
                    if let Ok(n) = n.parse::<usize>() {
                        group(n, &mut out);
                        i += 3 + end;
                        continue;
                    }
                }
            }
            if d == c {
                out.push(c);
                i += 2;
                continue;
            }
            if c == '\\' {
                match d {
                    'n' => out.push('\n'),
                    't' => out.push('\t'),
                    _ => {
                        out.push(d);
                    }
                }
                i += 2;
                continue;
            }
        }
        out.push(c);
        i += 1;
    }
    out
}
