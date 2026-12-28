import { getApiBaseUrl } from '#lib/utils/localRedirect.js';

const ATTEMPTS = 3;
const ATTEMPT_TIMEOUT_MS = 5000;
const RETRY_DELAY_MS = 1000;

/**
 * - `closing`: the hub accepted; the portal closes once the hub is fully online.
 * - `rf-unavailable`: the hub has no working RF transmitter, and keeps the portal open until it does.
 * - `always-enabled`: the hub is configured to keep the portal open.
 * - `refused`: the hub answered with another error.
 * - `unreachable`: no answer. The portal may already be gone, or this device left the hub's network.
 */
export type ClosePortalResult =
  'closing' | 'rf-unavailable' | 'always-enabled' | 'refused' | 'unreachable';

async function errorCode(res: Response): Promise<unknown> {
  try {
    return (await res.json())?.error;
  } catch {
    return undefined;
  }
}

/** Tells the hub that the user has completed setup, retrying a few times. */
export async function closePortal(): Promise<ClosePortalResult> {
  let result: ClosePortalResult = 'unreachable';
  for (let attempt = 0; attempt < ATTEMPTS; attempt++) {
    if (attempt > 0) await new Promise((resolve) => setTimeout(resolve, RETRY_DELAY_MS));
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), ATTEMPT_TIMEOUT_MS);
    try {
      const res = await fetch(getApiBaseUrl() + '/api/portal/close', {
        method: 'POST',
        signal: controller.signal,
      });
      if (res.ok) return 'closing';
      // Retried too: the transmitter is briefly gone while its pin is being changed
      const code = await errorCode(res);
      if (code === 'PortalAlwaysEnabled') return 'always-enabled';
      result = code === 'RfUnavailable' ? 'rf-unavailable' : 'refused';
    } catch {
      result = 'unreachable';
    } finally {
      clearTimeout(timeout);
    }
  }
  return result;
}
