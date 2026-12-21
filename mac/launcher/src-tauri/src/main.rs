// No console window on Windows release builds.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

fn main() {
    // Windows: the window is a WebView2. Windows 11 has it, most Windows 10 PCs have it through
    // Edge; without it a plain message box names it and says that PLAY.bat still starts the game.
    if !demons_souls_launcher_lib::webview2_ready() {
        return;
    }
    demons_souls_launcher_lib::run()
}
