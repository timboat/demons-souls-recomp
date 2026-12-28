/** Debounced saving: calls within `ms` make one save. Every callback given since the last save runs
 *  after it; a later call without one does not drop them. flush: a save that still waits runs now; undefined = none does. */
export function createSaver(save: () => Promise<unknown>, saved: () => void, ms = 250): ((after?: () => void) => void) & { flush: () => Promise<void> | undefined } {
  let timer: ReturnType<typeof setTimeout> | undefined;
  let pending: (() => void)[] = [];
  const go = async () => {
    clearTimeout(timer);
    timer = undefined;
    const run = pending;
    pending = [];
    await save();
    saved();
    run.forEach((f) => f());
  };
  const later = (after?: () => void) => {
    if (after) pending.push(after);
    clearTimeout(timer);
    timer = setTimeout(go, ms);
  };
  return Object.assign(later, { flush: () => (timer === undefined ? undefined : go()) });
}
