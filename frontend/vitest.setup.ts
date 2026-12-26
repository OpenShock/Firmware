import '@testing-library/jest-dom/vitest';

// jsdom has no layout, but bits-ui's scroll area expects this to exist
// eslint-disable-next-line compat/compat -- test-only stub
globalThis.ResizeObserver ??= class {
  observe() {}
  unobserve() {}
  disconnect() {}
};
