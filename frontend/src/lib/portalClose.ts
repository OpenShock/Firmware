import { getApiBaseUrl } from '#lib/utils/localRedirect.js';

const ATTEMPTS = 3;
const RETRY_DELAY_MS = 1000;

/**
 * - `closing`: the hub accepted; the portal closes once the hub is fully online.
 * - `refused`: the hub answered with an error.
 * - `unreachable`: no answer. The portal may already be gone, or this device left the hub's network.
 */
export type ClosePortalResult = 'closing' | 'refused' | 'unreachable';

/** Tells the hub that the user has completed setup, retrying a few times. */
export async function closePortal(): Promise<ClosePortalResult> {
  let result: ClosePortalResult = 'unreachable';
  for (let attempt = 0; attempt < ATTEMPTS; attempt++) {
    if (attempt > 0) await new Promise((resolve) => setTimeout(resolve, RETRY_DELAY_MS));
    try {
      const res = await fetch(getApiBaseUrl() + '/api/portal/close', { method: 'POST' });
      if (res.ok) return 'closing';
      result = 'refused';
    } catch {
      result = 'unreachable';
    }
  }
  return result;
}
