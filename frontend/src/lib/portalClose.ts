import { getApiBaseUrl } from '#lib/utils/localRedirect.js';

const ATTEMPTS = 3;
const RETRY_DELAY_MS = 1000;

/**
 * Signals the firmware that the user has completed setup.
 * The portal will close gracefully once the device is fully online.
 * Returns whether the hub confirmed it. The request is safe to repeat.
 */
export async function closePortal(): Promise<boolean> {
  for (let attempt = 1; ; attempt++) {
    try {
      const res = await fetch(getApiBaseUrl() + '/api/portal/close', { method: 'POST' });
      if (res.ok) return true;
      console.error('Failed to close the portal: HTTP ' + res.status);
    } catch (e) {
      console.error('Failed to close the portal: ', e);
    }
    if (attempt >= ATTEMPTS) return false;
    await new Promise((resolve) => setTimeout(resolve, RETRY_DELAY_MS));
  }
}
