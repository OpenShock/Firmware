import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

const original = Object.getOwnPropertyDescriptor(window, 'localStorage')!;

beforeEach(() => {
  vi.resetModules();
  // jsdom has no matchMedia, which the color scheme needs
  vi.stubGlobal('matchMedia', () => ({ matches: false, addEventListener: () => {} }));
});
afterEach(() => {
  Object.defineProperty(window, 'localStorage', original);
  vi.unstubAllGlobals();
});

describe('storage', () => {
  const broken: [string, PropertyDescriptor][] = [
    [
      'blocked',
      {
        get() {
          throw new DOMException('Denied', 'SecurityError');
        },
      },
    ],
    ['missing', { value: null }],
    [
      'full',
      {
        value: {
          getItem: () => null,
          setItem() {
            throw new DOMException('Full', 'QuotaExceededError');
          },
        },
      },
    ],
  ];

  it.each(broken)('lets the color scheme load and change when %s', async (_name, descriptor) => {
    Object.defineProperty(window, 'localStorage', { ...descriptor, configurable: true });

    await import('./browserFallbacks.js');
    const { colorScheme, ColorScheme } =
      await import('@openshock/svelte-core/state/color-scheme-state.svelte.js');

    expect(colorScheme.value).toBe(ColorScheme.System);
    colorScheme.value = ColorScheme.Light;
    expect(colorScheme.value).toBe(ColorScheme.Light);
    expect(localStorage.getItem('theme')).toBe('light');
    colorScheme.reset();
    expect(localStorage.getItem('theme')).toBeNull();
    colorScheme.dispose();
  });

  it('preserves an existing value under the storage probe key', async () => {
    localStorage.setItem('__storage_probe__', 'existing');
    try {
      await import('./browserFallbacks.js');
      expect(localStorage.getItem('__storage_probe__')).toBe('existing');
    } finally {
      localStorage.removeItem('__storage_probe__');
    }
  });

  it('leaves working storage alone', async () => {
    const before = window.localStorage;
    await import('./browserFallbacks.js');
    expect(window.localStorage).toBe(before);
    expect(before).toHaveLength(0);
  });
});

it('fills in Promise.withResolvers', async () => {
  const native = Promise.withResolvers;
  try {
    // @ts-expect-error -- as in an older browser
    delete Promise.withResolvers;
    await import('./browserFallbacks.js');
    const { promise, resolve } = Promise.withResolvers<number>();
    resolve(1);
    await expect(promise).resolves.toBe(1);
  } finally {
    Promise.withResolvers = native;
  }
});
