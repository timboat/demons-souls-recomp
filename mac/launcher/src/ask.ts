// A yes / no question. On Linux it is drawn in the page: the controller works the page (padnav.ts), and
// in Game Mode a second GTK window would open over the launcher. Elsewhere it is the system's dialog.
import { ask as systemAsk } from "@tauri-apps/plugin-dialog";
import { currentOs, t } from "./i18n";

export interface AskOptions {
  title?: string;
  kind?: "info" | "warning" | "error";
  okLabel?: string;
  cancelLabel?: string;
}

export function ask(text: string, o: AskOptions = {}): Promise<boolean> {
  return currentOs() === "linux" ? pageAsk(text, o) : systemAsk(text, o);
}

/** The question in the page. Escape, the controller's B and a click beside it are No. */
export function pageAsk(text: string, o: AskOptions = {}): Promise<boolean> {
  return new Promise((done) => {
    const back = document.activeElement as HTMLElement | null;
    const layer = document.createElement("div");
    layer.className = "ask-layer";
    const box = document.createElement("div");
    box.className = "ask-box";
    box.setAttribute("role", "alertdialog");
    box.setAttribute("aria-modal", "true");
    const head = document.createElement("h2");
    head.textContent = o.title ?? "Demon's Souls";
    const body = document.createElement("p");
    body.textContent = text;
    const row = document.createElement("div");
    row.className = "row ask-buttons";
    const no = document.createElement("button");
    no.textContent = o.cancelLabel ?? t("ask.no");
    const yes = document.createElement("button");
    yes.className = "primary";
    yes.textContent = o.okLabel ?? t("ask.yes");
    const end = (v: boolean) => {
      window.removeEventListener("keydown", key, true);
      layer.remove();
      back?.focus?.();
      done(v);
    };
    const key = (e: KeyboardEvent) => {
      if (e.key !== "Escape") return;
      e.preventDefault();
      e.stopPropagation();
      end(false);
    };
    window.addEventListener("keydown", key, true);
    no.addEventListener("click", () => end(false));
    yes.addEventListener("click", () => end(true));
    layer.addEventListener("click", (e) => e.target === layer && end(false));
    row.append(no, yes);
    box.append(head, body, row);
    layer.append(box);
    document.body.append(layer);
    // a warning (something is lost) starts on No
    (o.kind === "warning" ? no : yes).focus();
  });
}
