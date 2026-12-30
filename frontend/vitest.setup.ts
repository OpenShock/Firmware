import '@testing-library/jest-dom/vitest';

// Not in jsdom, and bits-ui needs it
// eslint-disable-next-line compat/compat -- defines it
globalThis.ResizeObserver ??= class {
  observe() {}
  unobserve() {}
  disconnect() {}
};
