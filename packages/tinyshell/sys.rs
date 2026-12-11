use std::ffi::CString;
use std::os::raw::{c_char, c_int, c_void};

unsafe extern "C" {
    fn fork() -> c_int;
    fn execve(path: *const c_char, argv: *const *const c_char, envp: *const *const c_char) -> c_int;
    fn pipe(fds: *mut c_int) -> c_int;
    fn fcntl(fd: c_int, cmd: c_int, arg: c_int) -> c_int;
    fn dup2(old: c_int, new: c_int) -> c_int;
    fn close(fd: c_int) -> c_int;
    fn waitpid(pid: c_int, status: *mut c_int, options: c_int) -> c_int;
    fn _exit(code: c_int) -> !;
    fn open(path: *const c_char, flags: c_int, ...) -> c_int;
    fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
    fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
    fn signal(sig: c_int, handler: usize) -> usize;
    fn memfd_create(name: *const c_char, flags: u32) -> c_int;
    fn lseek(fd: c_int, offset: i64, whence: c_int) -> i64;
    fn umask(mask: u32) -> u32;
}

pub const O_RDONLY: c_int = 0;
pub const O_WRONLY: c_int = 1;
pub const O_CREAT: c_int = 0o100;
pub const O_TRUNC: c_int = 0o1000;
pub const O_APPEND: c_int = 0o2000;
const SIGPIPE: c_int = 13;
const SIG_DFL: usize = 0;

pub fn cstr(s: &str) -> CString {
    CString::new(s.replace('\0', "")).unwrap()
}

pub fn spawn() -> i32 {
    unsafe { fork() }
}

pub fn exit_now(code: i32) -> ! {
    unsafe { _exit(code) }
}

pub fn make_pipe() -> Option<(i32, i32)> {
    let mut fds = [0 as c_int; 2];
    if unsafe { pipe(fds.as_mut_ptr()) } != 0 {
        return None;
    }
    Some((fds[0], fds[1]))
}

pub fn dup_fd(fd: i32) -> i32 {
    unsafe { fcntl(fd, 1030, 10) }
}

pub fn dup_to(old: i32, new: i32) -> bool {
    unsafe { dup2(old, new) >= 0 }
}

pub fn close_fd(fd: i32) {
    unsafe {
        close(fd);
    }
}

pub fn open_file(path: &str, flags: i32) -> i32 {
    let p = cstr(path);
    unsafe { open(p.as_ptr(), flags | 0o2000000, 0o666 as c_int) }
}

pub fn wait_pid(pid: i32) -> i32 {
    let mut status: c_int = 0;
    loop {
        let r = unsafe { waitpid(pid, &mut status, 0) };
        if r == pid {
            break;
        }
        if r < 0 && std::io::Error::last_os_error().raw_os_error() != Some(4) {
            return 127;
        }
    }
    if status & 0x7f == 0 {
        (status >> 8) & 0xff
    } else {
        128 + (status & 0x7f)
    }
}

pub fn read_fd(fd: i32, buf: &mut [u8]) -> isize {
    loop {
        let n = unsafe { read(fd, buf.as_mut_ptr() as *mut c_void, buf.len()) };
        if n < 0 && std::io::Error::last_os_error().raw_os_error() == Some(4) {
            continue;
        }
        return n;
    }
}

pub fn write_all(fd: i32, mut data: &[u8]) -> bool {
    while !data.is_empty() {
        let n = unsafe { write(fd, data.as_ptr() as *const c_void, data.len()) };
        if n < 0 {
            if std::io::Error::last_os_error().raw_os_error() == Some(4) {
                continue;
            }
            return false;
        }
        data = &data[n as usize..];
    }
    true
}

pub fn mem_file() -> i32 {
    unsafe { memfd_create(c"tinyshell".as_ptr(), 1) }
}

pub fn rewind(fd: i32) -> bool {
    unsafe { lseek(fd, 0, 0) == 0 }
}

pub fn get_umask() -> u32 {
    unsafe {
        let m = umask(0o22);
        umask(m);
        m
    }
}

pub fn set_umask(m: u32) {
    unsafe {
        umask(m);
    }
}

pub fn default_sigpipe() {
    unsafe {
        signal(SIGPIPE, SIG_DFL);
    }
}

pub fn exec(path: &str, argv: &[String], env: &[String]) -> i32 {
    let path_c = cstr(path);
    let argv_c: Vec<CString> = argv.iter().map(|a| cstr(a)).collect();
    let env_c: Vec<CString> = env.iter().map(|a| cstr(a)).collect();
    let mut argv_p: Vec<*const c_char> = argv_c.iter().map(|c| c.as_ptr()).collect();
    argv_p.push(std::ptr::null());
    let mut env_p: Vec<*const c_char> = env_c.iter().map(|c| c.as_ptr()).collect();
    env_p.push(std::ptr::null());
    unsafe { execve(path_c.as_ptr(), argv_p.as_ptr(), env_p.as_ptr()) };
    std::io::Error::last_os_error().raw_os_error().unwrap_or(0)
}
