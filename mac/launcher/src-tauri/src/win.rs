//! The few Windows calls the setup needs, with plain stand-ins elsewhere: a job object that kills
//! the setup child with the launcher (KILL_ON_JOB_CLOSE) and sets its priority, keep-awake while a
//! run works, free disk space, registry reads (WebView2, LongPathsEnabled, the WinINET proxy) and a
//! message box for before the webview exists. Nothing here changes a system setting.

use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};

#[cfg(windows)]
fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

#[cfg(windows)]
fn wide_path(p: &Path) -> Vec<u16> {
    use std::os::windows::ffi::OsStrExt;
    p.as_os_str().encode_wide().chain(std::iter::once(0)).collect()
}

/// A job object holding the setup child and everything it starts. Dropping it (the launcher
/// quits or dies) ends them all: Windows closes the handle and KILL_ON_JOB_CLOSE does the rest.
pub struct Job {
    #[cfg(windows)]
    h: windows_sys::Win32::Foundation::HANDLE,
}

// The handle is only a kernel object reference; Windows' job calls are thread-safe.
unsafe impl Send for Job {}
unsafe impl Sync for Job {}

impl Job {
    /// A new job; `low_priority`: every process in it runs at BELOW_NORMAL_PRIORITY_CLASS.
    #[cfg(windows)]
    pub fn new(low_priority: bool) -> std::io::Result<Job> {
        use windows_sys::Win32::System::JobObjects::*;
        use windows_sys::Win32::System::Threading::BELOW_NORMAL_PRIORITY_CLASS;
        unsafe {
            let h = CreateJobObjectW(std::ptr::null(), std::ptr::null());
            if h.is_null() {
                return Err(std::io::Error::last_os_error());
            }
            let job = Job { h };
            let mut info: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = std::mem::zeroed();
            info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if low_priority {
                info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_PRIORITY_CLASS;
                info.BasicLimitInformation.PriorityClass = BELOW_NORMAL_PRIORITY_CLASS;
            }
            let ok = SetInformationJobObject(
                h,
                JobObjectExtendedLimitInformation,
                &info as *const _ as *const core::ffi::c_void,
                std::mem::size_of::<JOBOBJECT_EXTENDED_LIMIT_INFORMATION>() as u32,
            );
            if ok == 0 {
                return Err(std::io::Error::last_os_error());
            }
            Ok(job)
        }
    }
    #[cfg(not(windows))]
    pub fn new(_low_priority: bool) -> std::io::Result<Job> {
        Ok(Job {})
    }

    /// Put a started child in the job. (What it started in its first instant is not caught; run.py
    /// starts nothing before it has read its arguments.)
    #[cfg(windows)]
    pub fn add(&self, child: &std::process::Child) -> std::io::Result<()> {
        use std::os::windows::io::AsRawHandle;
        use windows_sys::Win32::System::JobObjects::AssignProcessToJobObject;
        let ok = unsafe { AssignProcessToJobObject(self.h, child.as_raw_handle() as _) };
        if ok == 0 {
            return Err(std::io::Error::last_os_error());
        }
        Ok(())
    }
    #[cfg(not(windows))]
    pub fn add(&self, _child: &std::process::Child) -> std::io::Result<()> {
        Ok(())
    }

    /// End every process in the job now.
    #[cfg(windows)]
    pub fn terminate(&self) {
        unsafe {
            windows_sys::Win32::System::JobObjects::TerminateJobObject(self.h, 1);
        }
    }
    #[cfg(not(windows))]
    pub fn terminate(&self) {}
}

#[cfg(windows)]
impl Drop for Job {
    fn drop(&mut self) {
        unsafe {
            windows_sys::Win32::Foundation::CloseHandle(self.h);
        }
    }
}

/// While one of these lives on a thread, Windows does not go to sleep (SetThreadExecutionState is
/// a per-thread request, not a power setting; it ends with the guard or the thread).
pub struct KeepAwake(());

impl KeepAwake {
    pub fn new() -> KeepAwake {
        #[cfg(windows)]
        unsafe {
            use windows_sys::Win32::System::Power::*;
            SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
        }
        KeepAwake(())
    }
}

impl Drop for KeepAwake {
    fn drop(&mut self) {
        #[cfg(windows)]
        unsafe {
            use windows_sys::Win32::System::Power::*;
            SetThreadExecutionState(ES_CONTINUOUS);
        }
    }
}

/// Free bytes for the caller on the volume holding `p` (the nearest folder that exists).
#[cfg(windows)]
pub fn free_bytes(p: &Path) -> Option<u64> {
    use windows_sys::Win32::Storage::FileSystem::GetDiskFreeSpaceExW;
    let mut at = p.to_path_buf();
    while !at.exists() {
        at = at.parent()?.to_path_buf();
    }
    let w = wide_path(&at);
    let mut free: u64 = 0;
    let ok = unsafe { GetDiskFreeSpaceExW(w.as_ptr(), &mut free, std::ptr::null_mut(), std::ptr::null_mut()) };
    (ok != 0).then_some(free)
}
#[cfg(not(windows))]
pub fn free_bytes(p: &Path) -> Option<u64> {
    let mut at = p.to_path_buf();
    while !at.exists() {
        at = at.parent()?.to_path_buf();
    }
    let out = std::process::Command::new("df").arg("-k").arg(&at).output().ok()?;
    let t = String::from_utf8(out.stdout).ok()?;
    let kb: u64 = t.lines().nth(1)?.split_whitespace().nth(3)?.parse().ok()?;
    Some(kb * 1024)
}

/// Registry roots the launcher reads.
#[derive(Clone, Copy)]
pub enum Hive {
    CurrentUser,
    LocalMachine,
    /// HKLM's 32-bit view (WOW6432Node), where WebView2's machine-wide key often is.
    LocalMachine32,
}

#[cfg(windows)]
fn reg_get(hive: Hive, key: &str, name: &str, flags: u32) -> Option<Vec<u8>> {
    use windows_sys::Win32::System::Registry::*;
    let (root, extra) = match hive {
        Hive::CurrentUser => (HKEY_CURRENT_USER, 0),
        Hive::LocalMachine => (HKEY_LOCAL_MACHINE, RRF_SUBKEY_WOW6464KEY),
        Hive::LocalMachine32 => (HKEY_LOCAL_MACHINE, RRF_SUBKEY_WOW6432KEY),
    };
    let (k, n) = (wide(key), wide(name));
    let mut size: u32 = 0;
    unsafe {
        if RegGetValueW(root, k.as_ptr(), n.as_ptr(), flags | extra, std::ptr::null_mut(), std::ptr::null_mut(), &mut size) != 0 {
            return None;
        }
        let mut buf = vec![0u8; size as usize + 2];
        size = buf.len() as u32;
        if RegGetValueW(root, k.as_ptr(), n.as_ptr(), flags | extra, std::ptr::null_mut(), buf.as_mut_ptr() as _, &mut size) != 0 {
            return None;
        }
        buf.truncate(size as usize);
        Some(buf)
    }
}

/// A REG_DWORD value.
#[cfg(windows)]
pub fn reg_dword(hive: Hive, key: &str, name: &str) -> Option<u32> {
    let b = reg_get(hive, key, name, windows_sys::Win32::System::Registry::RRF_RT_REG_DWORD)?;
    Some(u32::from_le_bytes(b.get(..4)?.try_into().ok()?))
}
#[cfg(not(windows))]
pub fn reg_dword(_hive: Hive, _key: &str, _name: &str) -> Option<u32> {
    None
}

/// A REG_SZ value.
#[cfg(windows)]
pub fn reg_string(hive: Hive, key: &str, name: &str) -> Option<String> {
    let b = reg_get(hive, key, name, windows_sys::Win32::System::Registry::RRF_RT_REG_SZ)?;
    let w: Vec<u16> = b.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect();
    let s = String::from_utf16_lossy(&w);
    Some(s.trim_end_matches('\0').to_string())
}
#[cfg(not(windows))]
pub fn reg_string(_hive: Hive, _key: &str, _name: &str) -> Option<String> {
    None
}

/// Windows' "long paths" switch (setup.py: paths over 100 characters warn without it).
pub fn long_paths_enabled() -> bool {
    reg_dword(Hive::LocalMachine, r"SYSTEM\CurrentControlSet\Control\FileSystem", "LongPathsEnabled") == Some(1)
}

/// The WebView2 runtime the window needs is there (Evergreen: per machine in either registry view,
/// or per user). Anything but Windows: true.
pub fn webview2_present() -> bool {
    if !cfg!(windows) {
        return true;
    }
    const KEY: &str = r"SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    let ok = |v: Option<String>| v.is_some_and(|v| !v.is_empty() && v != "0.0.0.0");
    ok(reg_string(Hive::LocalMachine32, KEY, "pv")) || ok(reg_string(Hive::LocalMachine, KEY, "pv")) || ok(reg_string(Hive::CurrentUser, KEY, "pv"))
}

/// The WinINET proxy ("Internet Settings": ProxyEnable + ProxyServer), as host:port for https.
/// ProxyServer is "host:port" or "http=h:p;https=h:p;...".
pub fn wininet_proxy() -> Option<String> {
    const KEY: &str = r"Software\Microsoft\Windows\CurrentVersion\Internet Settings";
    if reg_dword(Hive::CurrentUser, KEY, "ProxyEnable") != Some(1) {
        return None;
    }
    parse_proxy_server(&reg_string(Hive::CurrentUser, KEY, "ProxyServer")?)
}

/// ProxyServer's https entry (or its only one).
pub fn parse_proxy_server(v: &str) -> Option<String> {
    let v = v.trim();
    if v.is_empty() {
        return None;
    }
    if !v.contains('=') {
        return Some(v.to_string());
    }
    let mut http = None;
    for part in v.split(';') {
        if let Some((k, val)) = part.split_once('=') {
            match k.trim().to_ascii_lowercase().as_str() {
                "https" => return Some(val.trim().to_string()).filter(|s| !s.is_empty()),
                "http" => http = Some(val.trim().to_string()),
                _ => {}
            }
        }
    }
    http.filter(|s| !s.is_empty())
}

/// A message box before (or without) the webview.
#[cfg(windows)]
pub fn message_box(title: &str, text: &str) {
    use windows_sys::Win32::UI::WindowsAndMessaging::*;
    let (t, c) = (wide(text), wide(title));
    unsafe { MessageBoxW(std::ptr::null_mut(), t.as_ptr(), c.as_ptr(), MB_OK | MB_ICONWARNING) };
}
#[cfg(not(windows))]
pub fn message_box(_title: &str, text: &str) {
    eprintln!("{text}");
}

/// What the message box says when there is no window to say it in. `error`: the runtime is there, but the
/// window failed with this.
pub fn no_window_text(error: Option<&str>) -> String {
    let what = match error {
        None => "The launcher cannot open: this PC does not have the Microsoft Edge WebView2 Runtime, which draws its window.\n\n\
                 Install it from Microsoft, then start the launcher again:"
            .to_string(),
        Some(e) => format!(
            "The launcher's window could not open. Usually the Microsoft Edge WebView2 Runtime, which draws it, is damaged.\n\n\
             Error: {}\n\nInstall or repair it from Microsoft, then start the launcher again:",
            e.chars().take(400).collect::<String>()
        ),
    };
    format!(
        "{what}\nhttps://developer.microsoft.com/microsoft-edge/webview2\n\n\
         PLAY.bat in the game's folder still starts the game without the launcher (with the default settings). If the \
         game is not installed yet, run SETUP.bat there."
    )
}

static WINDOW_UP: AtomicBool = AtomicBool::new(false);

/// The window was made: a later panic is not a failed start.
pub fn window_is_up() {
    WINDOW_UP.store(true, Ordering::SeqCst);
}

/// Windows: Tauri panics when it cannot make the window (a damaged WebView2), and a release build has no
/// console to print that to. Until window_is_up(), a panic of this (the main) thread shows a message box.
pub fn report_failed_start() {
    if !cfg!(windows) {
        return;
    }
    let main = std::thread::current().id();
    let before = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        before(info);
        if std::thread::current().id() != main || WINDOW_UP.load(Ordering::SeqCst) {
            return;
        }
        let p = info.payload();
        let why = p.downcast_ref::<String>().cloned().or_else(|| p.downcast_ref::<&str>().map(|s| s.to_string()));
        let text = no_window_text(Some(&why.unwrap_or_else(|| "unknown".into())));
        // on a thread of its own: a box pumps its thread's messages, and this one is inside the window code
        let _ = std::thread::spawn(move || message_box("Demon's Souls", &text)).join();
    }));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_box_names_the_runtime_and_play_bat() {
        for t in [no_window_text(None), no_window_text(Some("HRESULT(0x80070002)"))] {
            for want in ["Microsoft Edge WebView2 Runtime", "https://developer.microsoft.com/", "PLAY.bat", "SETUP.bat"] {
                assert!(t.contains(want), "{want}: {t}");
            }
            assert!(!t.contains("classic") && !t.contains('!'), "{t}");
        }
        assert!(no_window_text(Some("HRESULT(0x80070002)")).contains("0x80070002"));
    }

    #[test]
    fn proxy_server_forms() {
        assert_eq!(parse_proxy_server("proxy:8080").as_deref(), Some("proxy:8080"));
        assert_eq!(parse_proxy_server("http=a:1;https=b:2;ftp=c:3").as_deref(), Some("b:2"));
        assert_eq!(parse_proxy_server("http=a:1;ftp=c:3").as_deref(), Some("a:1"));
        assert_eq!(parse_proxy_server("ftp=c:3"), None);
        assert_eq!(parse_proxy_server(" "), None);
    }

    #[test]
    fn free_space_of_a_missing_folder_is_its_drive_s() {
        let d = std::env::temp_dir();
        let a = free_bytes(&d).unwrap();
        let b = free_bytes(&d.join("no/such/folder/yet")).unwrap();
        assert!(a > 0 && b > 0);
    }

    #[test]
    fn keep_awake_is_a_guard() {
        let g = KeepAwake::new();
        drop(g);
    }

    #[cfg(windows)]
    #[test]
    fn dropping_the_job_kills_its_child() {
        use std::process::{Command, Stdio};
        let job = Job::new(true).unwrap();
        // a child that would sleep for a minute
        let mut child = Command::new("cmd").args(["/d", "/c", "ping -n 60 127.0.0.1 >nul"]).stdout(Stdio::null()).spawn().unwrap();
        job.add(&child).unwrap();
        let t = std::time::Instant::now();
        drop(job);
        // (Windows ends a KILL_ON_JOB_CLOSE job's processes with exit code 0)
        child.wait().unwrap();
        assert!(t.elapsed().as_secs() < 10, "the child outlived its job");
    }

    #[cfg(windows)]
    #[test]
    fn terminate_ends_the_whole_tree() {
        use std::process::{Command, Stdio};
        let job = Job::new(false).unwrap();
        let mut child = Command::new("cmd").args(["/d", "/c", "ping -n 60 127.0.0.1 >nul"]).stdout(Stdio::null()).spawn().unwrap();
        job.add(&child).unwrap();
        job.terminate();
        assert_eq!(child.wait().unwrap().code(), Some(1));
    }
}
