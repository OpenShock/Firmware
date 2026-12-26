import { LedOverrideStopMessage } from '#lib/_fbs/open-shock/serialization/local/led-override-stop-message.js';
import { LedRequestError } from '#lib/_fbs/open-shock/serialization/local/led-request-error.js';
import { LocalToHubMessagePayload } from '#lib/_fbs/open-shock/serialization/local/local-to-hub-message-payload.js';
import { LocalToHubMessage } from '#lib/_fbs/open-shock/serialization/local/local-to-hub-message.js';
import { dispatchLedNotice } from '#lib/ledControl.js';
import type { Config } from '#lib/mappers/ConfigMapper.js';
import { hubState } from '#lib/stores/index.js';
import { ConnectionState, WebSocketClient } from '#lib/WebSocketClient.js';
import { cleanup, render, screen } from '@testing-library/svelte';
import { ByteBuffer } from 'flatbuffers';
import { toast } from 'svelte-sonner';
import { afterEach, beforeEach, expect, it, vi } from 'vitest';
import LedSection from './LedSection.svelte';

vi.mock('svelte-sonner', () => ({ toast: { error: vi.fn(), success: vi.fn() } }));

let clock = 0;
const sent: { type: LocalToHubMessagePayload; seq: number }[] = [];
const types = () => sent.map((m) => m.type);

// Every LED message has its seq in the same first field, so any of their classes reads it
function readSeq(msg: LocalToHubMessage): number {
  const payload = new LedOverrideStopMessage();
  msg.payload(payload);
  return payload.seq();
}

beforeEach(() => {
  // Later in every test: ledControl keeps the time it last sent at
  vi.useFakeTimers({ now: (clock += 1_000_000) });
  vi.spyOn(WebSocketClient.Instance, 'ConnectionState', 'get').mockReturnValue(
    ConnectionState.CONNECTED
  );
  vi.spyOn(WebSocketClient.Instance, 'Send').mockImplementation((data) => {
    const msg = LocalToHubMessage.getRootAsLocalToHubMessage(new ByteBuffer(data as Uint8Array));
    sent.push({ type: msg.payloadType(), seq: readSeq(msg) });
    return true;
  });
  vi.mocked(toast.error).mockClear();
  sent.length = 0;
  hubState.clientId = 1;
  hubState.config = {
    led: {
      mode: 'all',
      mono: { present: false, critical: 0, normal: 0 },
      rgb: { present: true, critical: 40000, normal: 5140 },
      rgbWarnAbove: 60000,
    },
  } as Config;
  render(LedSection);
});
afterEach(() => {
  cleanup();
  hubState.config = null;
  vi.useRealTimers();
  vi.restoreAllMocks();
});

async function press(key: string) {
  const slider = screen.getByRole('slider', { name: /^Normal/ });
  slider.dispatchEvent(new KeyboardEvent('keydown', { key, bubbles: true, cancelable: true }));
  await settle();
}
// Not tick(): that waits on the timers faked here
const settle = () => vi.advanceTimersByTimeAsync(50);
const saveButton = () => screen.getByRole('button', { name: /Save Brightness/ });

function refuse(seq: number, error: LedRequestError) {
  dispatchLedNotice({ kind: 'failed', error, owner: 1, seq });
}

it('has nothing to save once a slider is back where it was', async () => {
  await press('ArrowRight');
  expect(saveButton()).toBeEnabled();
  await press('ArrowLeft');
  expect(saveButton()).toBeDisabled();
  expect(types()).toContain(LocalToHubMessagePayload.LedOverrideStopMessage);
});

it('sends the draft again before saving, as the hub may have refused it', async () => {
  await press('ArrowRight');
  const draft = sent.find((m) => m.type === LocalToHubMessagePayload.LedDraftMessage)!;
  refuse(draft.seq, LedRequestError.LedTestRunning);
  sent.length = 0;

  saveButton().click();
  await settle();
  expect(types()).toEqual([
    LocalToHubMessagePayload.LedDraftMessage,
    LocalToHubMessagePayload.LedCommitDraftMessage,
  ]);
});

it('gives the reason once when the draft being saved is refused', async () => {
  await press('ArrowRight');
  sent.length = 0;
  saveButton().click();
  await settle();
  refuse(sent[0]!.seq, LedRequestError.LedTestRunning);
  refuse(sent[1]!.seq, LedRequestError.NotHeld);
  await settle();

  expect(toast.error).toHaveBeenCalledExactlyOnceWith(
    'Brightness not saved: the LED test is running'
  );
  expect(saveButton()).toBeEnabled();
});
