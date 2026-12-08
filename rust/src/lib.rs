mod sign;

#[cfg(target_os = "linux")]
mod freedesktop;

use std::ffi::CStr;
use std::fs;
use std::os::raw::{c_char, c_int};
use std::path::PathBuf;
use std::process::Command;

fn as_str<'a>(ptr: *const c_char) -> Option<&'a str> {
    if ptr.is_null() {
        return None;
    }
    unsafe { CStr::from_ptr(ptr) }.to_str().ok()
}

#[allow(dead_code)]
fn sanitize(value: &str) -> String {
    value
        .chars()
        .map(|c| if c.is_ascii_alphanumeric() || c == '-' || c == '_' { c } else { '_' })
        .collect()
}

#[allow(dead_code)]
fn secrets_dir() -> PathBuf {
    if let Ok(dir) = std::env::var("XBUILD_SECRETS_DIR") {
        return PathBuf::from(dir);
    }
    #[cfg(target_os = "macos")]
    {
        if let Ok(home) = std::env::var("HOME") {
            return PathBuf::from(home).join("Library/Application Support/xbuild/secrets");
        }
    }
    #[cfg(target_os = "windows")]
    {
        if let Ok(appdata) = std::env::var("APPDATA") {
            return PathBuf::from(appdata).join("xbuild\\secrets");
        }
    }
    if let Ok(xdg) = std::env::var("XDG_DATA_HOME") {
        return PathBuf::from(xdg).join("xbuild/secrets");
    }
    if let Ok(home) = std::env::var("HOME") {
        return PathBuf::from(home).join(".local/share/xbuild/secrets");
    }
    std::env::temp_dir().join("xbuild-secrets")
}

#[allow(dead_code)]
fn secret_path(service: &str, account: &str) -> PathBuf {
    secrets_dir().join(format!("{}.{}", sanitize(service), sanitize(account)))
}

#[cfg(target_os = "macos")]
fn keychain_store(service: &str, account: &str, secret: &str) -> Result<(), String> {
    let status = Command::new("security")
        .args(["add-generic-password", "-U", "-s", service, "-a", account, "-w", secret])
        .status()
        .map_err(|e| e.to_string())?;
    if status.success() { Ok(()) } else { Err(format!("security exited with {status}")) }
}

#[cfg(target_os = "macos")]
fn keychain_load(service: &str, account: &str) -> Result<String, String> {
    let output = Command::new("security")
        .args(["find-generic-password", "-s", service, "-a", account, "-w"])
        .output()
        .map_err(|e| e.to_string())?;
    if !output.status.success() {
        return Err(format!("security exited with {}", output.status));
    }
    String::from_utf8(output.stdout)
        .map(|value| value.trim_end_matches(|c| c == '\r' || c == '\n').to_string())
        .map_err(|e| e.to_string())
}

#[cfg(target_os = "macos")]
fn keychain_delete(service: &str, account: &str) -> Result<(), String> {
    let status = Command::new("security")
        .args(["delete-generic-password", "-s", service, "-a", account])
        .status()
        .map_err(|e| e.to_string())?;
    if status.success() { Ok(()) } else { Err(format!("security exited with {status}")) }
}

#[allow(dead_code)]
fn file_store(service: &str, account: &str, secret: &str) -> Result<(), String> {
    let path = secret_path(service, account);
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    fs::write(&path, secret.as_bytes()).map_err(|e| e.to_string())?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let _ = fs::set_permissions(&path, fs::Permissions::from_mode(0o600));
    }
    Ok(())
}

#[allow(dead_code)]
fn file_load(service: &str, account: &str) -> Result<String, String> {
    fs::read_to_string(secret_path(service, account)).map_err(|e| e.to_string())
}

#[allow(dead_code)]
fn file_delete(service: &str, account: &str) -> Result<(), String> {
    match fs::remove_file(secret_path(service, account)) {
        Ok(()) => Ok(()),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
        Err(e) => Err(e.to_string()),
    }
}

fn backend_store(service: &str, account: &str, secret: &str) -> Result<(), String> {
    #[cfg(target_os = "macos")]
    {
        keychain_store(service, account, secret)
    }
    #[cfg(target_os = "linux")]
    {
        // Use the Secret Service when a session bus is available; headless
        // machines fall back to the 0600 file store.
        if freedesktop::available() {
            if let Ok(()) = freedesktop::store(service, account, secret) {
                return Ok(());
            }
        }
        file_store(service, account, secret)
    }
    #[cfg(not(any(target_os = "macos", target_os = "linux")))]
    {
        file_store(service, account, secret)
    }
}

fn backend_load(service: &str, account: &str) -> Result<String, String> {
    #[cfg(target_os = "macos")]
    {
        keychain_load(service, account)
    }
    #[cfg(target_os = "linux")]
    {
        if freedesktop::available() {
            if let Ok(secret) = freedesktop::load(service, account) {
                return Ok(secret);
            }
        }
        file_load(service, account)
    }
    #[cfg(not(any(target_os = "macos", target_os = "linux")))]
    {
        file_load(service, account)
    }
}

fn backend_delete(service: &str, account: &str) -> Result<(), String> {
    #[cfg(target_os = "macos")]
    {
        keychain_delete(service, account)
    }
    #[cfg(target_os = "linux")]
    {
        let mut result = Err("secret not found".to_string());
        if freedesktop::available() {
            result = freedesktop::delete(service, account);
        }
        match file_delete(service, account) {
            Ok(()) => Ok(()),
            Err(_) => result,
        }
    }
    #[cfg(not(any(target_os = "macos", target_os = "linux")))]
    {
        file_delete(service, account)
    }
}

#[no_mangle]
pub extern "C" fn xbuild_security_store(
    service: *const c_char,
    account: *const c_char,
    secret: *const c_char,
) -> c_int {
    let (Some(service), Some(account), Some(secret)) =
        (as_str(service), as_str(account), as_str(secret))
    else {
        return -1;
    };
    match backend_store(service, account, secret) {
        Ok(()) => 0,
        Err(_) => -2,
    }
}

#[no_mangle]
pub extern "C" fn xbuild_security_load(
    service: *const c_char,
    account: *const c_char,
    buf: *mut c_char,
    buflen: usize,
) -> c_int {
    let (Some(service), Some(account)) = (as_str(service), as_str(account)) else {
        return -1;
    };
    if buf.is_null() || buflen == 0 {
        return -1;
    }
    match backend_load(service, account) {
        Ok(secret) => {
            let bytes = secret.as_bytes();
            let n = bytes.len().min(buflen - 1);
            unsafe {
                std::ptr::copy_nonoverlapping(bytes.as_ptr() as *const c_char, buf, n);
                *buf.add(n) = 0;
            }
            n as c_int
        }
        Err(_) => -2,
    }
}

#[no_mangle]
pub extern "C" fn xbuild_security_delete(
    service: *const c_char,
    account: *const c_char,
) -> c_int {
    let (Some(service), Some(account)) = (as_str(service), as_str(account)) else {
        return -1;
    };
    match backend_delete(service, account) {
        Ok(()) => 0,
        Err(_) => -2,
    }
}

#[no_mangle]
pub extern "C" fn xbuild_security_constant_time_eq(
    a: *const std::ffi::c_void,
    b: *const std::ffi::c_void,
    len: usize,
) -> c_int {
    if a.is_null() || b.is_null() {
        return 0;
    }
    let a = unsafe { std::slice::from_raw_parts(a as *const u8, len) };
    let b = unsafe { std::slice::from_raw_parts(b as *const u8, len) };
    let mut diff = 0u8;
    for i in 0..len {
        diff |= a[i] ^ b[i];
    }
    (diff == 0) as c_int
}

#[no_mangle]
pub extern "C" fn xbuild_security_backend() -> *const c_char {
    #[cfg(target_os = "macos")]
    {
        static NAME: &[u8] = b"macos-keychain\0";
        NAME.as_ptr() as *const c_char
    }
    #[cfg(target_os = "linux")]
    {
        static KEYRING: &[u8] = b"freedesktop-secrets\0";
        static FILE: &[u8] = b"file-0600\0";
        if freedesktop::available() {
            KEYRING.as_ptr() as *const c_char
        } else {
            FILE.as_ptr() as *const c_char
        }
    }
    #[cfg(not(any(target_os = "macos", target_os = "linux")))]
    {
        static NAME: &[u8] = b"file-0600\0";
        NAME.as_ptr() as *const c_char
    }
}
