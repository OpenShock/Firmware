import { untrack } from 'svelte';
import { SvelteMap } from 'svelte/reactivity';

export class UsedPinsStore {
  // $state does not proxy a Map; SvelteMap makes has() reactive for the pin selectors
  // By name, so two uses of one pin don't release each other
  #pins = new SvelteMap<string, number>();

  has(pin: number) {
    for (const used of this.#pins.values()) {
      if (used === pin) return true;
    }
    return false;
  }

  markPinUsed(pin: number, name: string) {
    // Called from effects, which must not come to depend on what they write here
    untrack(() => this.#pins.set(name, pin));
  }
}

export const usedPins = new UsedPinsStore();
