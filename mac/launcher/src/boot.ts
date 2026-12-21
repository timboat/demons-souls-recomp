// The launcher's first frame. index.html starts hidden (class "booting"); the page shows once its words are in
// the right language: at once when lib.rs start_script left the saved language and the system in
// window.__dsStart, else after main.ts has read the settings.
import { invoke } from "@tauri-apps/api/core";
import { pickLang, setLang, setOs, translateDom } from "./i18n";

const start = (window as { __dsStart?: { lang?: string; os?: string } }).__dsStart;

/** The words are in: show the page. */
export function booted() {
  document.documentElement.classList.remove("booting");
}

/** The settings, with the launcher's language filled in when none was ever chosen. */
export async function loadSettings<T extends { uiLang: string }>(): Promise<T> {
  const s = await invoke<T>("get_settings");
  s.uiLang = pickLang(s.uiLang);
  return s;
}

if (start) {
  setOs(start.os ?? "");
  setLang(pickLang(sessionStorage.getItem("uiLang") || start.lang));
  translateDom();
  booted();
}
