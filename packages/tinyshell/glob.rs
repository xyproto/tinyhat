// Patterns use \ to escape a character, so that text from variables never acts as a wildcard

pub fn star_only(lit: &str) -> String {
    let mut out = String::new();
    for c in lit.chars() {
        if matches!(c, '?' | '[' | ']' | '\\') {
            out.push('\\');
        }
        out.push(c);
    }
    out
}

pub fn has_wildcard(pat: &str) -> bool {
    let mut esc = false;
    for c in pat.chars() {
        if esc {
            esc = false;
        } else if c == '\\' {
            esc = true;
        } else if c == '*' || c == '?' {
            return true;
        } else if c == '[' {
            return pat[pat.find('[').unwrap_or(0)..].contains(']');
        }
    }
    false
}

pub fn unescape(pat: &str) -> String {
    let mut out = String::new();
    let mut esc = false;
    for c in pat.chars() {
        if esc {
            out.push(c);
            esc = false;
        } else if c == '\\' {
            esc = true;
        } else {
            out.push(c);
        }
    }
    out
}

pub fn escape(text: &str) -> String {
    let mut out = String::new();
    for c in text.chars() {
        if matches!(c, '*' | '?' | '[' | ']' | '\\') {
            out.push('\\');
        }
        out.push(c);
    }
    out
}

fn class_match(p: &[char], mut i: usize, c: char) -> Option<(bool, usize)> {
    let negate = i < p.len() && (p[i] == '!' || p[i] == '^');
    if negate {
        i += 1;
    }
    let mut matched = false;
    let mut first = true;
    while i < p.len() && (first || p[i] != ']') {
        first = false;
        if p[i] == '[' && i + 1 < p.len() && p[i + 1] == ':' {
            if let Some(end) = (i + 2..p.len().saturating_sub(1)).find(|&j| p[j] == ':' && p[j + 1] == ']') {
                let name: String = p[i + 2..end].iter().collect();
                if posix_class(&name, c) {
                    matched = true;
                }
                i = end + 2;
                continue;
            }
        }
        let mut lo = p[i];
        if lo == '\\' && i + 1 < p.len() {
            i += 1;
            lo = p[i];
        }
        if i + 2 < p.len() && p[i + 1] == '-' && p[i + 2] != ']' {
            let mut hi = p[i + 2];
            let mut step = 3;
            if hi == '\\' && i + 3 < p.len() {
                hi = p[i + 3];
                step = 4;
            }
            if lo <= c && c <= hi {
                matched = true;
            }
            i += step;
        } else {
            if lo == c {
                matched = true;
            }
            i += 1;
        }
    }
    if i >= p.len() {
        return None;
    }
    Some((matched != negate, i + 1))
}

pub fn posix_class(name: &str, c: char) -> bool {
    match name {
        "alpha" => c.is_ascii_alphabetic(),
        "digit" => c.is_ascii_digit(),
        "alnum" => c.is_ascii_alphanumeric(),
        "upper" => c.is_ascii_uppercase(),
        "lower" => c.is_ascii_lowercase(),
        "space" => c.is_ascii_whitespace(),
        "blank" => c == ' ' || c == '\t',
        "punct" => c.is_ascii_punctuation(),
        "xdigit" => c.is_ascii_hexdigit(),
        "print" => !c.is_ascii_control(),
        "graph" => c.is_ascii_graphic(),
        "cntrl" => c.is_ascii_control(),
        _ => false,
    }
}

fn match_from(p: &[char], t: &[char]) -> bool {
    let (mut pi, mut ti) = (0, 0);
    let mut star: Option<(usize, usize)> = None;
    while ti < t.len() {
        if pi < p.len() {
            match p[pi] {
                '*' => {
                    star = Some((pi, ti));
                    pi += 1;
                    continue;
                }
                '?' => {
                    pi += 1;
                    ti += 1;
                    continue;
                }
                '[' => {
                    if let Some((ok, next)) = class_match(p, pi + 1, t[ti]) {
                        if ok {
                            pi = next;
                            ti += 1;
                            continue;
                        }
                    } else if t[ti] == '[' {
                        pi += 1;
                        ti += 1;
                        continue;
                    }
                }
                '\\' if pi + 1 < p.len() => {
                    if p[pi + 1] == t[ti] {
                        pi += 2;
                        ti += 1;
                        continue;
                    }
                }
                c => {
                    if c == t[ti] {
                        pi += 1;
                        ti += 1;
                        continue;
                    }
                }
            }
        }
        match star {
            Some((sp, st)) => {
                pi = sp + 1;
                ti = st + 1;
                star = Some((sp, st + 1));
            }
            None => return false,
        }
    }
    while pi < p.len() && p[pi] == '*' {
        pi += 1;
    }
    pi == p.len()
}

pub fn matches(pat: &str, text: &str) -> bool {
    let p: Vec<char> = pat.chars().collect();
    let t: Vec<char> = text.chars().collect();
    match_from(&p, &t)
}

fn split_components(pat: &str) -> Vec<String> {
    pat.split('/').map(|s| s.to_string()).collect()
}

pub fn expand(pat: &str) -> Vec<String> {
    let absolute = pat.starts_with('/');
    let comps = split_components(pat.trim_start_matches('/'));
    let mut paths: Vec<String> = vec![if absolute { "/".to_string() } else { String::new() }];
    for (n, comp) in comps.iter().enumerate() {
        let last = n == comps.len() - 1;
        let mut next = Vec::new();
        if comp.is_empty() {
            for p in &paths {
                next.push(if p.ends_with('/') || p.is_empty() { p.clone() } else { format!("{p}/") });
            }
            paths = next;
            continue;
        }
        for p in &paths {
            if !has_wildcard(comp) {
                let candidate = format!("{p}{}", unescape(comp));
                if std::fs::symlink_metadata(&candidate).is_ok() {
                    next.push(if last { candidate } else { format!("{candidate}/") });
                }
                continue;
            }
            let dir = if p.is_empty() { ".".to_string() } else { p.clone() };
            let Ok(rd) = std::fs::read_dir(&dir) else { continue };
            let mut names: Vec<String> = rd.filter_map(|e| e.ok()).map(|e| e.file_name().to_string_lossy().into_owned()).collect();
            names.sort();
            for name in names {
                if name.starts_with('.') && !comp.starts_with('.') && !comp.starts_with("\\.") {
                    continue;
                }
                if matches(comp, &name) {
                    let candidate = format!("{p}{name}");
                    if last {
                        next.push(candidate);
                    } else if std::fs::metadata(&candidate).map(|m| m.is_dir()).unwrap_or(false) {
                        next.push(format!("{candidate}/"));
                    }
                }
            }
        }
        paths = next;
    }
    if pat.ends_with('/') {
        return paths;
    }
    paths.into_iter().map(|p| if p.len() > 1 && p.ends_with('/') { p[..p.len() - 1].to_string() } else { p }).collect()
}
