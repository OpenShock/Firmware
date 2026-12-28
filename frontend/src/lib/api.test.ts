import { OtaChannel } from '#lib/_fbs/open-shock/serialization/local/ota-channel.js';
import { toast } from 'svelte-sonner';
import { afterEach, beforeEach, expect, it, vi } from 'vitest';
import { checkOtaUpdates, forgetWifiNetwork } from './api.js';
import { closePortal } from './portalClose.js';
import { hubState } from './stores/index.js';
import { describeError } from './utils/errorMessages.js';

vi.mock('svelte-sonner', () => ({ toast: { error: vi.fn(), success: vi.fn() } }));

const fetchMock = vi.fn<typeof fetch>();

beforeEach(() => {
  vi.stubGlobal('window', { location: { hostname: '4.3.2.1' } });
  vi.stubGlobal('fetch', fetchMock);
  vi.useFakeTimers();
  fetchMock.mockReset();
  vi.mocked(toast.error).mockClear();
  hubState.connected = true;
});
afterEach(() => {
  hubState.connected = false;
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

it('confirms that an update check started, and only then', async () => {
  fetchMock.mockResolvedValueOnce(new Response(null, { status: 200 }));
  await checkOtaUpdates(OtaChannel.Stable);
  expect(toast.success).toHaveBeenCalledExactlyOnceWith('Update check started');

  fetchMock.mockResolvedValueOnce(new Response(null, { status: 500 }));
  await checkOtaUpdates(OtaChannel.Stable);
  expect(toast.success).toHaveBeenCalledTimes(1);
  expect(toast.error).toHaveBeenCalledTimes(1);
});

it('changes nothing while disconnected', async () => {
  hubState.connected = false;
  await forgetWifiNetwork('Home');
  expect(fetchMock).not.toHaveBeenCalled();
  expect(toast.error).toHaveBeenCalledWith('Failed to forget network');
});

it('describes hub error codes', () => {
  expect(describeError('too_many_credentials')).toMatch(/no room for another WiFi network/);
  expect(describeError('Wrong password')).toBe('Wrong password');
  expect(describeError(null)).toBe('Unknown error');
});

it('does not retry when the portal is set to stay open', async () => {
  fetchMock.mockResolvedValueOnce(new Response('{"error":"PortalAlwaysEnabled"}', { status: 409 }));
  expect(await closePortal()).toBe('always-enabled');
  expect(fetchMock).toHaveBeenCalledTimes(1);
});

it('limits each close attempt even if the hub never replies', async () => {
  fetchMock.mockImplementation(
    (_url, init) =>
      new Promise((_resolve, reject) => {
        init?.signal?.addEventListener('abort', () => reject(new Error('Timed out')));
      })
  );
  const result = closePortal();
  await vi.advanceTimersByTimeAsync(17_000);
  expect(fetchMock).toHaveBeenCalledTimes(3);
  expect(await result).toBe('unreachable');
});

it('retries closing the portal and tells why it failed', async () => {
  const run = async () => {
    const result = closePortal();
    await vi.runAllTimersAsync();
    return result;
  };
  fetchMock.mockImplementation(async () => new Response(null, { status: 500 }));
  expect(await run()).toBe('refused');
  expect(fetchMock).toHaveBeenCalledTimes(3);

  fetchMock.mockImplementation(
    async () => new Response('{"error":"RfUnavailable"}', { status: 503 })
  );
  expect(await run()).toBe('rf-unavailable');

  // The transmitter was only being moved to another pin
  fetchMock.mockResolvedValueOnce(new Response('{"error":"RfUnavailable"}', { status: 503 }));
  fetchMock.mockResolvedValueOnce(new Response(null, { status: 200 }));
  expect(await run()).toBe('closing');

  fetchMock.mockRejectedValue(new TypeError('Failed to fetch'));
  expect(await run()).toBe('unreachable');

  fetchMock.mockRejectedValueOnce(new TypeError('Failed to fetch'));
  fetchMock.mockResolvedValueOnce(new Response(null, { status: 200 }));
  expect(await run()).toBe('closing');
});
