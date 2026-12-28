// Fills in what svelte-core needs while its modules load, so import this before anything that uses it. Without it, a
// browser that blocks site data, or a captive portal WebView without DOM storage, shows a blank page.

export {}; // A module, for its side effects only

function memoryStorage(): Storage {
  const items = new Map<string, string>();
  return {
    get length() {
      return items.size;
    },
    clear: () => items.clear(),
    getItem: (key) => items.get(key) ?? null,
    key: (index) => [...items.keys()][index] ?? null,
    removeItem: (key) => void items.delete(key),
    setItem: (key, value) => void items.set(key, String(value)),
  };
}

function isUsable(name: 'localStorage' | 'sessionStorage'): boolean {
  try {
    const probe = '__storage_probe__';
    const storage = window[name];
    const existing = storage.getItem(probe);
    storage.setItem(probe, existing ?? probe);
    if (existing === null) storage.removeItem(probe);
    return true;
  } catch {
    return false; // Blocked, missing (null) or full
  }
}

for (const name of ['localStorage', 'sessionStorage'] as const) {
  if (isUsable(name)) continue;
  try {
    Object.defineProperty(window, name, { value: memoryStorage(), configurable: true });
  } catch (e) {
    console.error(`Failed to replace ${name}: `, e);
  }
}

// Safari before 17.4 and Chrome before 119; svelte-core's confirm dialogs use it
Promise.withResolvers ??= function <T>() {
  let resolve!: PromiseWithResolvers<T>['resolve'];
  let reject!: PromiseWithResolvers<T>['reject'];
  const promise = new Promise<T>((res, rej) => {
    resolve = res;
    reject = rej;
  });
  return { promise, resolve, reject };
};
