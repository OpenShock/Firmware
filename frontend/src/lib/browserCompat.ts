// Works around browser gaps that svelte-core doesn't handle. Import this before anything that loads svelte-core: its
// color scheme reads localStorage as soon as the module is evaluated, and an exception there leaves a blank page.

class MemoryStorage implements Storage {
  readonly #items = new Map<string, string>();

  get length() {
    return this.#items.size;
  }
  clear() {
    this.#items.clear();
  }
  getItem(key: string) {
    return this.#items.get(key) ?? null;
  }
  key(index: number) {
    return [...this.#items.keys()][index] ?? null;
  }
  removeItem(key: string) {
    this.#items.delete(key);
  }
  setItem(key: string, value: string) {
    this.#items.set(key, value);
  }
}

function isUsable(name: 'localStorage' | 'sessionStorage'): boolean {
  try {
    // Throws when site data is blocked, is null in a WebView without DOM storage
    const storage = window[name];
    const key = '__openshock_probe';
    storage.setItem(key, key);
    storage.removeItem(key);
    return true;
  } catch {
    return false;
  }
}

export function installBrowserCompat() {
  for (const name of ['localStorage', 'sessionStorage'] as const) {
    if (isUsable(name)) continue;
    Object.defineProperty(window, name, { value: new MemoryStorage(), configurable: true });
  }

  // Safari before 17.4 and Chrome before 119; the confirm dialogs need it
  if (typeof Promise.withResolvers !== 'function') {
    Promise.withResolvers = function <T>() {
      let resolve!: (value: T | PromiseLike<T>) => void;
      let reject!: (reason?: unknown) => void;
      const promise = new Promise<T>((res, rej) => {
        resolve = res;
        reject = rej;
      });
      return { promise, resolve, reject };
    };
  }
}

installBrowserCompat();
