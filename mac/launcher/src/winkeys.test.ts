import { describe, expect, it } from "vitest";
import rs from "../src-tauri/src/launcher_ini.rs?raw";
import { MOUSE, keyNameOf } from "./winkeys";

const ev = (code: string, keyCode: number) => ({ code, keyCode });

describe("the Controls page's key names (cellPad.c's PAD_KEYS names)", () => {
  it("are the names launcher_ini.rs takes", () => {
    const table = rs.slice(rs.indexOf("const NAMED: &str"));
    const names = new Set(table.slice(table.indexOf('"') + 1, table.indexOf('";')).split(/[\s\\]+/));
    const made = new Set<string>(MOUSE);
    for (let vk = 8; vk < 256; vk++) for (const code of ["", "ShiftRight", "ControlRight", "AltRight"]) {
      const n = keyNameOf(ev(code, vk), true);
      if (n && n.length > 1) made.add(n);
    }
    expect([...made].filter((n) => !names.has(n))).toEqual([]);
    expect([...names].filter((n) => !made.has(n))).toEqual([]);
  });

  it("stores letters by their place unless keys by letter", () => {
    expect(keyNameOf(ev("KeyW", 90), false)).toBe("W"); // AZERTY's Z, where US has W
    expect(keyNameOf(ev("KeyW", 90), true)).toBe("Z");
    expect(keyNameOf(ev("Semicolon", 77), false)).toBe("M"); // no US letter at that place
    expect(keyNameOf(ev("KeyM", 188), false)).toBe("COMMA"); // AZERTY's comma
  });

  it("refuses the game's own keys and skips unknown ones", () => {
    for (const vk of [112, 118, 119, 120, 122, 123, 91]) expect(keyNameOf(ev("", vk), false)).toBeNull();
    expect(keyNameOf(ev("Pause", 19), false)).toBe("");
    expect(keyNameOf(ev("Numpad3", 99), false)).toBe("NUM3");
    expect(keyNameOf(ev("Digit3", 51), false)).toBe("3");
  });
});
