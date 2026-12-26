import { afterEach, describe, expect, it, vi } from 'vitest';
import { installBrowserCompat } from './browserCompat';

const originalStorage = Object.getOwnPropertyDescriptor(window, 'localStorage')!;
const originalWithResolvers = Promise.withResolvers;

afterEach(() => {
  Object.defineProperty(window, 'localStorage', originalStorage);
  Promise.withResolvers = originalWithResolvers;
  vi.resetModules();
});

const broken: [string, () => unknown][] = [
  [
    'throws',
    () => {
      throw new DOMException('blocked', 'SecurityError');
    },
  ],
  ['is null', () => null],
  [
    'refuses writes',
    () => ({
      getItem: () => null,
      setItem: () => {
        throw new DOMException('full', 'QuotaExceededError');
      },
    }),
  ],
];

describe('installBrowserCompat', () => {
  it.each(broken)('lets the color scheme load and change when localStorage %s', async (_, get) => {
    Object.defineProperty(window, 'localStorage', { get, configurable: true });
    vi.stubGlobal('matchMedia', () => ({ matches: false, addEventListener: () => {} }));

    installBrowserCompat();
    const { colorScheme, ColorScheme } =
      await import('@openshock/svelte-core/state/color-scheme-state.svelte.js');

    colorScheme.value = ColorScheme.Light;
    expect(colorScheme.value).toBe(ColorScheme.Light);
    expect(window.localStorage.getItem('theme')).toBe('light');
    colorScheme.reset();
    colorScheme.dispose();
    expect(window.localStorage.getItem('theme')).toBeNull();
    vi.unstubAllGlobals();
  });

  it('leaves working storage alone', () => {
    const before = window.localStorage;
    installBrowserCompat();
    expect(window.localStorage).toBe(before);
    expect(before).toHaveLength(0);
  });

  it('adds Promise.withResolvers where it is missing', async () => {
    Reflect.deleteProperty(Promise, 'withResolvers');
    installBrowserCompat();
    const { promise, resolve } = Promise.withResolvers<number>();
    resolve(3);
    await expect(promise).resolves.toBe(3);
  });
});
