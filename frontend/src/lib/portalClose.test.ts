import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { closePortal } from './portalClose';

const fetchMock = vi.fn<() => Promise<Response>>();

beforeEach(() => {
  vi.useFakeTimers();
  vi.stubGlobal('window', { location: { hostname: '10.10.10.10' } });
  vi.stubGlobal('fetch', fetchMock);
  vi.spyOn(console, 'error').mockImplementation(() => {});
});

afterEach(() => {
  fetchMock.mockReset();
  vi.useRealTimers();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

describe('closePortal', () => {
  it('retries an HTTP error and a failed request until the hub confirms', async () => {
    fetchMock
      .mockResolvedValueOnce(new Response(null, { status: 500 }))
      .mockRejectedValueOnce(new TypeError('network'))
      .mockResolvedValueOnce(new Response(null, { status: 200 }));

    const result = closePortal();
    await vi.runAllTimersAsync();
    await expect(result).resolves.toBe(true);
    expect(fetchMock).toHaveBeenCalledTimes(3);
  });

  it('gives up after three attempts', async () => {
    fetchMock.mockImplementation(async () => new Response(null, { status: 500 }));

    const result = closePortal();
    await vi.runAllTimersAsync();
    await expect(result).resolves.toBe(false);
    expect(fetchMock).toHaveBeenCalledTimes(3);
  });
});
