// The Randomiser's Run choice, by the old classic launcher's rules
// (fill_runs, restore_run). Nothing here is stored: the chosen number only goes to Play.

export interface Run {
  number: number;
  mode: string;
  hp: string;
}
export interface Runs {
  runs: Run[];
  /** The one played when none is picked. */
  last: number;
}

export const isRandom = (game: string) => game === "random" || game === "random_enemies" || game === "random_both";
const GAME_OF: Record<string, string> = { items: "random", enemies: "random_enemies", both: "random_both" };

/** The box's entries: the runs there are, then a new one (highest + 1). */
export function runEntries(list: Runs): { number: number; mode: string; isNew: boolean }[] {
  const out = list.runs.map((r) => ({ number: r.number, mode: r.mode, isNew: false }));
  const next = list.runs.length ? Math.max(...list.runs.map((r) => r.number)) + 1 : 1;
  if (next <= 9999) out.push({ number: next, mode: "", isNew: true });
  return out;
}

/** The chosen run while the box still has it (a run that failed to build is not last.txt's), else
 *  the last played one. `chosen` 0 = none yet. */
export function selectRun(list: Runs, chosen: number): number {
  const numbers = runEntries(list).map((e) => e.number);
  return numbers.includes(chosen) ? chosen : numbers.includes(list.last) ? list.last : numbers[0];
}

export interface RunSettings {
  gameCopy: string;
  randomHp: string;
}

/** What run `n` brings back: the mode and enemy HP it was last played with (a new run has none, so
 *  the choices stay). `keepGame`: the player has just chosen the Game, only the HP comes back. */
export function restoreRun(list: Runs, n: number, s: RunSettings, keepGame = false): RunSettings {
  const run = list.runs.find((r) => r.number === n);
  const game = (run && GAME_OF[run.mode]) || s.gameCopy;
  const enemies = !!run && (run.mode === "enemies" || run.mode === "both");
  return { gameCopy: keepGame ? s.gameCopy : game, randomHp: enemies ? (run.hp === "own" ? "own" : "") : s.randomHp };
}
