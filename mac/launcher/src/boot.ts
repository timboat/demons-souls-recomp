// The launcher's first frame. index.html starts hidden (class "booting"). lib.rs start_script leaves the saved
// language and the system in window.__dsStart, so the words and the system's rows are right at once; the page
// shows when main.ts has the settings and the first status in it (booted), or after 1.5 s if those are slow.
import { invoke } from "@tauri-apps/api/core";
import { lang, pickLang, setLang, setOs, translateDom } from "./i18n";

const start = (window as { __dsStart?: { lang?: string; os?: string; osName?: string } }).__dsStart;

/** The page is ready: show it. */
export function booted() {
  document.documentElement.classList.remove("booting");
}

/** The rows only one system has (data-os="macos" etc., a space-separated list) shown there alone, and its name. */
export function markOs(os: string, osName: string) {
  setOs(os);
  document.documentElement.dataset.os = os;
  document.querySelectorAll<HTMLElement>("[data-os]").forEach((el) => {
    if (el === document.documentElement) return;
    const here = (el.dataset.os ?? "").split(/\s+/).includes(os);
    el.classList.toggle("hidden", !here);
    // an <option> of one system only: not offered elsewhere (hidden is not enough in every web view)
    if (el instanceof HTMLOptionElement) el.disabled = !here;
  });
  const sub = document.querySelector<HTMLElement>(".brand-sub");
  if (sub) sub.textContent = `recomp · ${osName}`;
}

/** The settings, with the launcher's language filled in when none was ever chosen. */
export async function loadSettings<T extends { uiLang: string }>(): Promise<T> {
  const s = await invoke<T>("get_settings");
  s.uiLang = pickLang(s.uiLang);
  return s;
}

if (start) {
  if (start.os) markOs(start.os, start.osName ?? "");
  setLang(pickLang(sessionStorage.getItem("uiLang") || start.lang));
  translateDom();
  const ui = document.querySelector<HTMLSelectElement>("#ui-lang");
  if (ui) ui.value = lang();
  setTimeout(booted, 1500);
}
